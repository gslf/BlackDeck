/* BlackDeck - script engine: symbols.
 *
 * Name lookup for the compiler. Variables, built-in functions and script
 * functions live in separate namespaces (a name followed by '(' is always a
 * function), so `len = len("abc")` is legal.
 *
 * A variable name is searched in this order: locals of the scope being
 * compiled, built-in constants, globals. An unknown name becomes a new
 * global; reading it before it is assigned is a runtime error.
 */
#include "vm/vm_i.h"

/* How the value of a built-in constant is obtained. */
enum {
    CK_VALUE,                                 /* fixed: the `val` of the table entry */
    CK_COLS, CK_FW, CK_FH,                    /* font metrics, fixed while the app runs */
    CK_FG, CK_BG, CK_DIM, CK_HI,              /* colours of the current theme */
    CK_SYS                                    /* CK_SYS + SYS_x: depends on screen(), read with OP_SYS */
};

/* Built-in constants. */
static const struct {
    const char *name;
    int16_t kind;                             /* CK_* */
    int32_t val;
} consts_tab[] = {
    { "UP", CK_VALUE, K_UP }, { "DOWN", CK_VALUE, K_DOWN },
    { "LEFT", CK_VALUE, K_LEFT }, { "RIGHT", CK_VALUE, K_RIGHT },
    { "ENTER", CK_VALUE, K_ENTER }, { "BKSP", CK_VALUE, K_BKSP },
    { "TAB", CK_VALUE, K_TAB }, { "ESC", CK_VALUE, K_ESC },
    { "OK", CK_VALUE, K_OK }, { "TOUCH", CK_VALUE, K_TOUCH },
    { "CHORD", CK_VALUE, K_CHORD }, { "W", CK_VALUE, LCD_W },
    { "COLS", CK_COLS, 0 }, { "FW", CK_FW, 0 }, { "FH", CK_FH, 0 },
    { "FG", CK_FG, 0 }, { "BG", CK_BG, 0 }, { "DIM", CK_DIM, 0 }, { "HI", CK_HI, 0 },
    { "H", CK_SYS + SYS_H, 0 }, { "ROWS", CK_SYS + SYS_ROWS, 0 },
};

/* Slot of a local variable of the current scope, -1 if there is none. The
 * newest declaration wins. */
int vm_find_local(Vm *c, const char *name)
{
    Scope *sc = &c->scope[c->cur];
    for (int i = sc->n - 1; i >= 0; i--) {
        if (!strcmp(sc->name[i], name))
            return i;
    }
    return -1;
}

/* Adds a local slot to the current scope and returns its index. The name ""
 * makes a hidden slot that no source name can match. */
int vm_add_local(Vm *c, const char *name)
{
    Scope *sc = &c->scope[c->cur];
    if (sc->n >= SC_LOCALS) {
        vm_c_err(c, "too many local variables (max %d)", SC_LOCALS);
        return 0;
    }
    bd_strlcpy(sc->name[sc->n], name, SC_NAME);
    return sc->n++;
}

/* Index of a global variable, created if the name is new. */
static int find_global(Vm *c, const char *name)
{
    for (int i = 0; i < c->nglobals; i++) {
        if (!strcmp(c->gname[i], name))
            return i;
    }
    if (c->nglobals >= SC_GLOBALS) {
        vm_c_err(c, "too many variables (max %d)", SC_GLOBALS);
        return 0;
    }
    bd_strlcpy(c->gname[c->nglobals], name, SC_NAME);
    return c->nglobals++;
}

/* True if the name is a built-in constant. */
bool vm_is_const(const char *name)
{
    for (int i = 0; i < ARRAY_N(consts_tab); i++) {
        if (!strcmp(consts_tab[i].name, name))
            return true;
    }
    return false;
}

/* What a variable name refers to: a local, a built-in constant or a global
 * (created on first use). */
Ref vm_resolve(Vm *c, const char *name)
{
    Ref r = { R_LOCAL, vm_find_local(c, name), 0 };
    if (r.idx >= 0)
        return r;
    for (int i = 0; i < ARRAY_N(consts_tab); i++) {
        if (strcmp(consts_tab[i].name, name))
            continue;
        r.kind = R_CONST;
        switch (consts_tab[i].kind) {
        case CK_VALUE:
            r.val = consts_tab[i].val;
            break;
        case CK_COLS:
            r.val = COLS;
            break;
        case CK_FW:
            r.val = FW;
            break;
        case CK_FH:
            r.val = FH;
            break;
        case CK_FG:
            r.val = T.fg;
            break;
        case CK_BG:
            r.val = T.bg;
            break;
        case CK_DIM:
            r.val = T.dim;
            break;
        case CK_HI:
            r.val = T.hi;
            break;
        default:
            r.kind = R_SYS;
            r.idx = consts_tab[i].kind - CK_SYS;
            break;
        }
        return r;
    }
    r.kind = R_GLOBAL;
    r.idx = find_global(c, name);
    return r;
}

/* Emits the code that pushes the value of a variable or constant. */
void vm_emit_get(Vm *c, Ref r)
{
    if (r.kind == R_LOCAL)
        vm_emit_op8(c, OP_GETL, r.idx);
    else if (r.kind == R_GLOBAL)
        vm_emit_op8(c, OP_GETG, r.idx);
    else if (r.kind == R_SYS)
        vm_emit_op8(c, OP_SYS, r.idx);
    else
        vm_emit_int(c, r.val);
}

/* Emits the code that pops a value into a variable; `r` is a local or a global. */
void vm_emit_set(Vm *c, Ref r)
{
    vm_emit_op8(c, r.kind == R_LOCAL ? OP_SETL : OP_SETG, r.idx);
}

/* Takes a name that is about to be assigned and resolves it into *r (this
 * keeps the name buffer out of the recursive parser frames). `what` is the
 * text for the "expected ..." error; with `declare` the name becomes a local
 * of the current scope if it is not one already. False on error. */
NOINLINE bool vm_target(Vm *c, Ref *r, const char *what, bool declare)
{
    char name[SC_NAME];
    if (!vm_take_name(c, name, what))
        return false;
    if (vm_is_const(name)) {
        vm_c_err(c, "'%s' is a built-in constant", name);
        return false;
    }
    if (declare && vm_find_local(c, name) < 0)
        vm_add_local(c, name);
    *r = vm_resolve(c, name);
    return !c->failed;
}

/* Id (BI_*) of a built-in function, -1 if the name is not one. */
int vm_find_builtin(const char *name)
{
    for (int i = 0; i < BI_COUNT; i++) {
        if (!strcmp(vm_bi_tab[i].name, name))
            return i;
    }
    return -1;
}

/* Index of a script function. An unknown name is added as "called but not
 * defined yet", which lets code call functions that are defined further down. */
int vm_find_fn(Vm *c, const char *name)
{
    for (int i = 0; i < c->nfn; i++) {
        if (!strcmp(c->fn[i].name, name))
            return i;
    }
    if (c->nfn >= SC_FUNCS) {
        vm_c_err(c, "too many functions (max %d)", SC_FUNCS);
        return 0;
    }
    Fn *f = &c->fn[c->nfn];
    memset(f, 0, sizeof *f);
    bd_strlcpy(f->name, name, SC_NAME);
    f->nparams = -1;
    f->call_argc = -1;
    return c->nfn++;
}
