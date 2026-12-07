/* BlackDeck - script engine: statement parser and compiler entry point.
 *
 * Statements end at a line break or ';'; blocks (if / while / for / fn) end
 * with `end`, after which no separator is needed. Code is emitted while
 * parsing, in one pass; functions may be called before they are defined, the
 * checks left open are done when the definition (or the end of the file)
 * is reached.
 */
#include "vm/vm_i.h"

#define BLOCK_COST 3                          /* recursion budget charged per nested block */

/* What a statement that starts with a name turned out to be (st_target). */
enum {
    NAME_NONE,                                /* nothing to do: error already reported */
    NAME_CALL,                                /* function call */
    NAME_INDEXED,                             /* name[...] = ..., the read of `name` is emitted */
    NAME_VAR                                  /* name = ... */
};

static void statement(Vm *c);

/* True for a token that ends a block: end, else, elif or the end of the file. */
static bool block_end(int t)
{
    return t == T_EOF || t == T_END || t == T_ELSE || t == T_ELIF;
}

/* Parses statements up to the end of the enclosing block. */
NOINLINE static void stmts(Vm *c)
{
    for (;;) {
        while (c->tok.type == T_NL)
            vm_next(c);
        if (block_end(c->tok.type))
            break;
        statement(c);
    }
}

/* Parses the body of an if / while / for / fn. */
NOINLINE static void block(Vm *c)
{
    if (!vm_enter(c, BLOCK_COST))
        return;
    c->blockdepth++;
    stmts(c);
    c->blockdepth--;
    c->depth -= BLOCK_COST;
}

/* A simple statement must be followed by a line break, ';' or a block end. */
static void end_stmt(Vm *c)
{
    if (c->tok.type == T_NL)
        vm_next(c);
    else if (!block_end(c->tok.type))
        vm_err_expected(c, "end of line");
}

/* Arithmetic opcode of a compound assignment token (+= ...), -1 if it is not one. */
static int compound(int tok)
{
    switch (tok) {
    case T_PLUSEQ:
        return OP_ADD;
    case T_MINUSEQ:
        return OP_SUB;
    case T_STAREQ:
        return OP_MUL;
    case T_SLASHEQ:
        return OP_DIV;
    case T_PCTEQ:
        return OP_MOD;
    default:
        return -1;
    }
}

/* Takes the name that starts a statement and says what the statement is
 * (NAME_*): for NAME_CALL *bi / *fi are set as in vm_call(), for NAME_INDEXED the
 * read of the variable is emitted, for NAME_VAR *r is the variable to assign.
 * Kept apart so that the name buffer is not in a frame that recurses. */
NOINLINE static int st_target(Vm *c, int *bi, int *fi, Ref *r)
{
    char name[SC_NAME];
    if (!vm_take_name(c, name, "a statement"))
        return NAME_NONE;
    if (c->tok.type == T_LP) {
        *bi = vm_find_builtin(name);
        *fi = *bi < 0 ? vm_find_fn(c, name) : -1;
        return c->failed ? NAME_NONE : NAME_CALL;
    }
    *r = vm_resolve(c, name);
    if (c->tok.type == T_LB) {
        vm_emit_get(c, *r);
        return NAME_INDEXED;
    }
    if (c->tok.type != T_ASSIGN && compound(c->tok.type) < 0) {
        vm_err_expected(c, "'=' or '('");
        return NAME_NONE;
    }
    if (r->kind != R_LOCAL && r->kind != R_GLOBAL) {
        vm_c_err(c, "'%s' is a built-in constant", name);
        return NAME_NONE;
    }
    return NAME_VAR;
}

/* Statement that starts with a name: a call whose result is dropped, or an
 * assignment (plain or compound) to a variable or to an array element. */
NOINLINE static void st_name(Vm *c)
{
    int bi = -1, fi = -1, op;
    Ref r = { 0, 0, 0 };
    switch (st_target(c, &bi, &fi, &r)) {
    case NAME_CALL:
        vm_call(c, bi, fi);
        vm_emit_op(c, OP_POP);
        break;
    case NAME_INDEXED:
        /* a[i][j]... : every index but the last is a read; the last one
         * stays on the stack with its array for OP_SETINDEX */
        for (;;) {
            vm_next(c);
            vm_expr(c, PREC_OR);
            if (!vm_expect(c, T_RB, "']'"))
                return;
            if (c->tok.type != T_LB)
                break;
            vm_emit_op(c, OP_INDEX);
        }
        op = compound(c->tok.type);
        if (op >= 0) {                        /* a[i] += v: read a[i] from a copy of the pair */
            vm_emit_op(c, OP_DUP2);
            vm_emit_op(c, OP_INDEX);
        } else if (c->tok.type != T_ASSIGN) {
            vm_err_expected(c, "'='");
            return;
        }
        vm_next(c);
        vm_expr(c, PREC_OR);
        if (op >= 0)
            vm_emit_op(c, op);
        vm_emit_op(c, OP_SETINDEX);
        break;
    case NAME_VAR:
        op = compound(c->tok.type);
        if (op >= 0)
            vm_emit_get(c, r);
        vm_next(c);
        vm_expr(c, PREC_OR);
        if (op >= 0)
            vm_emit_op(c, op);
        vm_emit_set(c, r);
        break;
    }
}

/* if cond [then] ... {elif cond [then] ...} [else ...] end */
NOINLINE static void st_if(Vm *c)
{
    int ends = NOJ;                           /* chain of the jumps from each branch to the end */
    int line = c->tok.line;
    vm_next(c);
    for (;;) {
        vm_expr(c, PREC_OR);
        vm_accept(c, T_THEN);
        int jf = vm_emit_jump(c, OP_JMPF, NOJ);
        block(c);
        if (c->tok.type == T_ELIF || c->tok.type == T_ELSE) {
            bool last = c->tok.type == T_ELSE;
            vm_next(c);
            ends = vm_emit_jump(c, OP_JMP, ends);
            vm_patch(c, jf);
            if (!last)
                continue;
            block(c);
        } else {
            vm_patch(c, jf);
        }
        break;
    }
    vm_expect_end(c, "if", line);
    vm_patch(c, ends);
}

/* Opens a loop whose top is at the address `top`. Past the nesting limit an
 * error is reported and a valid (unused) entry is returned. */
static Loop *push_loop(Vm *c, int top, bool is_for)
{
    if (c->nloop >= SC_LOOPS) {
        vm_c_err(c, "loops nested too deep (max %d)", SC_LOOPS);
        return &c->loop[0];
    }
    Loop *l = &c->loop[c->nloop++];
    l->top = (uint16_t)top;
    l->brk = l->cont = NOJ;
    l->is_for = is_for;
    return l;
}

/* while cond [do] ... end */
NOINLINE static void st_while(Vm *c)
{
    int line = c->tok.line;
    vm_next(c);
    Loop *l = push_loop(c, c->ncode, false);
    vm_expr(c, PREC_OR);
    vm_accept(c, T_DO);
    l->brk = (uint16_t)vm_emit_jump(c, OP_JMPF, l->brk);
    block(c);
    vm_expect_end(c, "while", line);
    vm_emit_loop(c, l->top);
    vm_patch(c, l->brk);
    if (!c->failed)
        c->nloop--;
}

/* for v = a to b [step s] [do] ... end
 *
 * The limit and the step are evaluated once and kept in two hidden local
 * slots. Code layout:
 *
 *         v = a; lim = b; stp = s
 *   top:  if not FORTEST(v, lim, stp) goto out
 *         body                      (continue jumps to next)
 *   next: v = v + stp, or goto out if that overflows (FORSTEP)
 *         goto top
 *   out:
 */
NOINLINE static void st_for(Vm *c)
{
    Ref v;
    int line = c->tok.line;
    vm_next(c);
    if (!vm_target(c, &v, "a variable name after 'for'", c->cur == 1))    /* loop vars are local in fn */
        return;
    if (!vm_expect(c, T_ASSIGN, "'='"))
        return;
    vm_expr(c, PREC_OR);
    vm_emit_set(c, v);
    if (!vm_expect(c, T_TO, "'to'"))
        return;
    int lim = vm_add_local(c, ""), stp = vm_add_local(c, "");
    vm_expr(c, PREC_OR);
    vm_emit_op8(c, OP_SETL, lim);
    if (vm_accept(c, T_STEP))
        vm_expr(c, PREC_OR);
    else
        vm_emit_int(c, 1);
    vm_emit_op8(c, OP_SETL, stp);
    vm_accept(c, T_DO);
    Loop *l = push_loop(c, c->ncode, true);
    vm_emit_get(c, v);
    vm_emit_op8(c, OP_GETL, lim);
    vm_emit_op8(c, OP_GETL, stp);
    vm_emit_op(c, OP_FORTEST);
    l->brk = (uint16_t)vm_emit_jump(c, OP_JMPF, l->brk);
    block(c);
    vm_expect_end(c, "for", line);
    vm_patch(c, l->cont);
    vm_emit_get(c, v);
    vm_emit_op8(c, OP_GETL, stp);
    l->brk = (uint16_t)vm_emit_jump(c, OP_FORSTEP, l->brk);
    vm_emit_set(c, v);
    vm_emit_loop(c, l->top);
    vm_patch(c, l->brk);
    if (!c->failed)
        c->nloop--;
}

/* fn name(params) ... end
 *
 * Only at the top level. The body is compiled in place, with a jump over it;
 * it ends with an implicit `return nil`. */
NOINLINE static void st_fn(Vm *c)
{
    char name[SC_NAME];
    int line = c->tok.line;
    vm_next(c);
    if (c->cur || c->blockdepth) {
        vm_c_err(c, "fn must be at the top level");
        c->cerr_line = line;
        return;
    }
    if (!vm_take_name(c, name, "a function name"))
        return;
    if (vm_find_builtin(name) >= 0) {
        vm_c_err(c, "'%s' is a built-in function", name);
        return;
    }
    int fi = vm_find_fn(c, name);
    if (c->failed)
        return;
    Fn *f = &c->fn[fi];
    if (f->nparams >= 0) {
        vm_c_err(c, "function '%s' defined twice", name);
        return;
    }
    int skip = vm_emit_jump(c, OP_JMP, NOJ);
    c->cur = 1;
    c->scope[1].n = 0;
    if (!vm_expect(c, T_LP, "'('"))
        return;
    if (c->tok.type != T_RP) {
        for (;;) {
            char pn[SC_NAME];
            if (!vm_take_name(c, pn, "a parameter name"))
                return;
            if (c->scope[1].n >= SC_PARAMS) {
                vm_c_err(c, "too many parameters (max %d)", SC_PARAMS);
                return;
            }
            if (vm_find_local(c, pn) >= 0) {
                vm_c_err(c, "parameter '%s' repeated", pn);
                return;
            }
            vm_add_local(c, pn);
            if (!vm_accept(c, T_COMMA))
                break;
        }
    }
    if (!vm_expect(c, T_RP, "')'"))
        return;
    f->nparams = (int8_t)c->scope[1].n;
    f->addr = (uint16_t)c->ncode;
    if (f->call_argc >= 0 && f->call_argc != f->nparams) {
        /* an earlier call, compiled before this definition, was wrong */
        vm_c_err(c, "%s() takes %d argument%s, got %d", name, f->nparams, f->nparams == 1 ? "" : "s",
                 f->call_argc);
        c->cerr_line = (int)f->call_line;
        return;
    }
    block(c);
    vm_expect_end(c, "fn", line);
    vm_emit_op(c, OP_NIL);
    vm_emit_op(c, OP_RET);
    f->nlocals = (uint8_t)c->scope[1].n;
    c->cur = 0;
    vm_patch(c, skip);
}

/* local name [= value]
 * (never nests, so the name can sit on the stack) */
NOINLINE static void st_local(Vm *c)
{
    char name[SC_NAME];
    vm_next(c);
    if (!vm_take_name(c, name, "a variable name after 'local'"))
        return;
    if (vm_is_const(name)) {
        vm_c_err(c, "'%s' is a built-in constant", name);
        return;
    }
    if (vm_accept(c, T_ASSIGN))               /* value first: local x = x reads the old x */
        vm_expr(c, PREC_OR);
    else
        vm_emit_op(c, OP_NIL);
    int idx = vm_find_local(c, name);
    if (idx < 0)
        idx = vm_add_local(c, name);
    vm_emit_op8(c, OP_SETL, idx);
}

/* Parses one statement. */
static void statement(Vm *c)
{
    switch (c->tok.type) {
    case T_ID:
        st_name(c);
        break;
    case T_IF:                                /* no separator needed after 'end' */
        st_if(c);
        return;
    case T_WHILE:
        st_while(c);
        return;
    case T_FOR:
        st_for(c);
        return;
    case T_FN:
        st_fn(c);
        return;
    case T_BREAK:
    case T_CONTINUE: {
        bool brk = c->tok.type == T_BREAK;
        if (!c->nloop) {
            vm_c_err(c, "'%s' outside a loop", brk ? "break" : "continue");
            return;
        }
        vm_next(c);
        Loop *l = &c->loop[c->nloop - 1];
        if (brk)
            l->brk = (uint16_t)vm_emit_jump(c, OP_JMP, l->brk);
        else if (l->is_for)                   /* to the step code, not known yet */
            l->cont = (uint16_t)vm_emit_jump(c, OP_JMP, l->cont);
        else
            vm_emit_loop(c, l->top);
        break;
    }
    case T_RETURN:
        vm_next(c);
        if (c->tok.type == T_NL || block_end(c->tok.type))
            vm_emit_op(c, OP_NIL);
        else
            vm_expr(c, PREC_OR);
        vm_emit_op(c, OP_RET);
        break;
    case T_LOCAL:
        st_local(c);
        break;
    default:
        vm_err_expected(c, "a statement");
        return;
    }
    end_stmt(c);
}

/* Compiles a whole source file into c->code. Returns false on a compile
 * error (text in c->cerr, line in c->cerr_line).
 *
 * The program starts with OP_RESERVE n, which makes room for the top-level
 * locals; n is only known at the end and is filled in then. */
bool vm_compile(Vm *c, const char *src, size_t len)
{
    c->p = src;
    c->end = src + len;
    c->line = 1;
    c->tok.line = 1;
    vm_next(c);
    vm_emit_op8(c, OP_RESERVE, 0);
    stmts(c);
    if (!c->failed && c->tok.type != T_EOF) {
        char b[24];
        vm_c_err(c, "%s without a matching block", vm_tok_desc(c, b, sizeof b));
    }
    vm_emit_op(c, OP_HALT);
    for (int i = 0; i < c->nfn && !c->failed; i++) {
        if (c->fn[i].nparams < 0) {
            vm_c_err(c, "unknown function '%s'", c->fn[i].name);
            c->cerr_line = (int)c->fn[i].call_line;
        }
    }
    if (c->failed)
        return false;
    c->code[1] = (uint8_t)c->scope[0].n;
    return true;
}
