/* BlackDeck - script engine: expression parser.
 *
 * Recursive descent with precedence climbing; the code for an expression is
 * emitted while it is parsed and leaves exactly one value on the VM stack.
 *
 * The parser recurses on the C stack, which is small on the device, so:
 *   - every level of recursion is charged to a budget (vm_enter), and source
 *     nested deeper than SC_DEPTH is a clean "nesting too deep" error;
 *   - helpers that need a name buffer or other large locals are NOINLINE, so
 *     that those bytes are not part of the frames that recurse.
 */
#include "vm/vm_i.h"

/* Charges `cost` levels to the recursion budget before the parser goes one
 * level deeper. False (with an error past the limit) means: do not recurse.
 * On success the caller gives the levels back (c->depth -= cost) when done. */
bool vm_enter(Vm *c, int cost)
{
    if (c->failed)
        return false;
#ifdef SCRIPT_TEST
    char probe = 0;                           /* its address tracks the deepest C stack use */
    if (!test_sp_lo || (uintptr_t)&probe < test_sp_lo)
        test_sp_lo = (uintptr_t)&probe;
#endif
    c->depth += cost;
    if (c->depth > SC_DEPTH) {
        vm_c_err(c, "nesting too deep");
        return false;
    }
    return true;
}

/* String literal (the current token is T_STR, it is not consumed): decodes
 * the escapes into a heap string, registers it as a constant - identical
 * literals share one - and emits the code that pushes it. */
NOINLINE static void str_const(Vm *c)
{
    const char *p = c->tok.start, *e = p + c->tok.len;
    uint32_t off = vm_new_str(c, (uint32_t)c->tok.len);
    if (!off) {
        vm_c_err(c, "out of memory");
        return;
    }
    char *d = STRP(c, off);
    uint32_t n = 0;
    while (p < e) {
        if (*p == '\\' && p + 1 < e) {
            d[n++] = (char)esc_char((unsigned char)p[1]);
            p += 2;
        } else {
            d[n++] = *p++;
        }
    }
    d[n] = 0;
    BLK(c, off)->aux = n;                     /* escapes can make it shorter than the token */
    int k;
    for (k = 0; k < c->nconsts; k++) {
        if (STRLEN(c, c->consts[k]) == n && !memcmp(STRP(c, c->consts[k]), d, n))
            break;
    }
    if (k < c->nconsts) {                     /* duplicate: give the block back */
        if (off + BSIZE(BLK(c, off)) == c->top) {
            c->top = off;
            POISON(c->heap + off, c->heap_size - off);
        }
    } else {
        if (c->nconsts >= SC_CONSTS) {
            vm_c_err(c, "too many different strings (max %d)", SC_CONSTS);
            return;
        }
        c->consts[c->nconsts++] = off;
    }
    vm_emit_op(c, OP_STR);
    vm_emit16(c, k);
}

/* Arguments of a call, after the '(' and up to the ')' (consumed). Emits
 * the code that pushes them and returns how many there are. */
NOINLINE static int call_args(Vm *c)
{
    int n = 0;
    if (!vm_enter(c, 1))
        return 0;
    if (c->tok.type != T_RP) {
        for (;;) {
            vm_expr(c, PREC_OR);
            if (++n > SC_ARGS) {
                vm_c_err(c, "too many arguments");
                break;
            }
            if (!vm_accept(c, T_COMMA))
                break;
        }
    }
    vm_expect(c, T_RP, "')'");
    c->depth--;
    return n;
}

/* Takes an identifier. A call: returns true with the builtin index in *bi,
 * or -1 there and the function index in *fi (the caller parses the
 * arguments, so the name is not kept on the C stack while the parser
 * recurses). A variable: emits the read and returns false. */
NOINLINE static bool ident(Vm *c, int *bi, int *fi)
{
    char name[SC_NAME];
    if (!vm_take_name(c, name, "a name"))
        return false;
    if (c->tok.type != T_LP) {
        vm_emit_get(c, vm_resolve(c, name));
        return false;
    }
    *bi = vm_find_builtin(name);
    *fi = *bi < 0 ? vm_find_fn(c, name) : -1;
    return !c->failed;
}

/* Call of the built-in `bi` (if >= 0) or of the script function `fi`. The
 * current token is the '('. Parses the arguments, checks their number and
 * emits the call, which leaves the result on the stack. */
NOINLINE void vm_call(Vm *c, int bi, int fi)
{
    int line = c->prevline;                   /* line of the function name, for the errors */
    vm_next(c);
    int n = call_args(c);
    if (c->failed)
        return;
    if (bi >= 0) {
        int lo = vm_bi_tab[bi].min, hi = vm_bi_tab[bi].max;
        if (n < lo || n > hi) {
            if (hi == lo) {
                vm_c_err(c, "%s() takes %d argument%s, got %d", vm_bi_tab[bi].name, lo,
                         lo == 1 ? "" : "s", n);
            } else {
                vm_c_err(c, "%s() takes %d to %d arguments, got %d", vm_bi_tab[bi].name, lo, hi, n);
            }
            c->cerr_line = line;
            return;
        }
        vm_emit_op8(c, OP_BUILTIN, bi);
        vm_emit(c, n);
        return;
    }
    Fn *f = &c->fn[fi];
    if (f->nparams >= 0 && f->nparams != n) {
        vm_c_err(c, "%s() takes %d argument%s, got %d", f->name, f->nparams, f->nparams == 1 ? "" : "s", n);
        c->cerr_line = line;
        return;
    }
    if (f->nparams < 0 && f->call_argc < 0) {
        /* first call of a function that is not defined yet: remember it,
         * the check is done when the definition is found */
        f->call_argc = (int16_t)n;
        f->call_line = (uint32_t)line;
    }
    vm_emit_op8(c, OP_CALL, fi);
    vm_emit(c, n);
}

/* Array literal [a, b, ...]; the current token is the '['. A comma after
 * the last element is allowed. */
static void array_literal(Vm *c)
{
    int n = 0;
    vm_next(c);
    if (c->tok.type != T_RB) {
        for (;;) {
            vm_expr(c, PREC_OR);
            if (++n > SC_ARR_LIT) {
                vm_c_err(c, "array literal too long (max %d)", SC_ARR_LIT);
                break;
            }
            if (!vm_accept(c, T_COMMA) || c->tok.type == T_RB)
                break;
        }
    }
    vm_expect(c, T_RB, "']'");
    vm_emit_op(c, OP_ARRAY);
    vm_emit16(c, n);
}

/* Operand of an expression: a prefix operator and its operand, or a literal,
 * a variable, a call or a bracketed expression followed by any number of
 * [index] suffixes. */
static void unary(Vm *c)
{
    int bi, fi;
    if (!vm_enter(c, 1))
        return;
    switch (c->tok.type) {
    case T_MINUS:
        vm_next(c);
        unary(c);
        vm_emit_op(c, OP_NEG);
        c->depth--;
        return;
    case T_NOT:                               /* binds looser than comparisons: not a == b */
        vm_next(c);
        vm_expr(c, PREC_CMP);
        vm_emit_op(c, OP_NOT);
        c->depth--;
        return;
    case T_INT:
        vm_emit_int(c, c->tok.ival);
        vm_next(c);
        break;
    case T_STR:
        str_const(c);
        vm_next(c);
        break;
    case T_NIL:
        vm_next(c);
        vm_emit_op(c, OP_NIL);
        break;
    case T_TRUE:
        vm_next(c);
        vm_emit_int(c, 1);
        break;
    case T_FALSE:
        vm_next(c);
        vm_emit_int(c, 0);
        break;
    case T_LP:
        vm_next(c);
        vm_expr(c, PREC_OR);
        vm_expect(c, T_RP, "')'");
        break;
    case T_LB:
        array_literal(c);
        break;
    case T_ID:
        if (ident(c, &bi, &fi))
            vm_call(c, bi, fi);
        break;
    default:
        vm_err_expected(c, "a value");
        return;
    }
    while (c->tok.type == T_LB) {             /* indexing */
        vm_next(c);
        vm_expr(c, PREC_OR);
        vm_expect(c, T_RB, "']'");
        vm_emit_op(c, OP_INDEX);
    }
    c->depth--;
}

/* Opcode and precedence (*prec) of a binary operator token; -1 and 0 if the
 * token is not one. */
static int binop(int tok, int *prec)
{
    switch (tok) {
    case T_OR:    *prec = PREC_OR;  return OP_JOR;
    case T_AND:   *prec = PREC_AND; return OP_JAND;
    case T_EQ:    *prec = PREC_CMP; return OP_EQ;
    case T_NE:    *prec = PREC_CMP; return OP_NE;
    case T_LT:    *prec = PREC_CMP; return OP_LT;
    case T_LE:    *prec = PREC_CMP; return OP_LE;
    case T_GT:    *prec = PREC_CMP; return OP_GT;
    case T_GE:    *prec = PREC_CMP; return OP_GE;
    case T_PLUS:  *prec = PREC_ADD; return OP_ADD;
    case T_MINUS: *prec = PREC_ADD; return OP_SUB;
    case T_STAR:  *prec = PREC_MUL; return OP_MUL;
    case T_SLASH: *prec = PREC_MUL; return OP_DIV;
    case T_PCT:   *prec = PREC_MUL; return OP_MOD;
    default:      *prec = 0;        return -1;
    }
}

/* Parses an expression made of operators of precedence `minp` or higher
 * (PREC_OR = any expression). All binary operators are left associative;
 * `and` / `or` short-circuit and give one of their operands. */
void vm_expr(Vm *c, int minp)
{
    if (!vm_enter(c, 1))
        return;
    unary(c);
    for (;;) {
        int prec, op = binop(c->tok.type, &prec);
        if (op < 0 || prec < minp)
            break;
        vm_next(c);
        if (op == OP_JAND || op == OP_JOR) {
            int j = vm_emit_jump(c, op, NOJ);
            vm_expr(c, prec + 1);
            vm_patch(c, j);
        } else {
            vm_expr(c, prec + 1);
            vm_emit_op(c, op);
        }
    }
    if (c->tok.type == T_ASSIGN && minp == PREC_OR)
        vm_c_err(c, "unexpected '=' (use == to compare)");
    c->depth--;
}
