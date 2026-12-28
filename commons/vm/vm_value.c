/* BlackDeck - script engine: values.
 *
 * Runtime errors, creation of strings and arrays on the script heap, and the
 * value operations shared by the interpreter loop and the built-in functions
 * (conversion to text, concatenation, equality).
 *
 * GC rule: every allocation can run the collector, so a function that
 * allocates while holding an object that is not on the VM stack or in a
 * global parks it in Vm.tmp[] first.
 */
#include "vm/vm_i.h"

/* Name of a value type for error messages and type(). */
const char *vm_type_name(uint32_t t)
{
    return t == V_INT ? "number" : t == V_STR ? "string" : t == V_ARR ? "array" : "nil";
}

/* Reports a runtime error (printf style) and stops the program. Only the
 * first reason to stop is kept. */
void vm_rt_err(Vm *vm, const char *fmt, ...)
{
    va_list ap;
    if (vm->stop)
        return;
    va_start(ap, fmt);
    vsnprintf(vm->err, sizeof vm->err, fmt, ap);
    va_end(ap);
    vm->stop = ST_ERR;
}

/* New string value with a copy of p[0..len). On failure: runtime error, nil. */
Val vm_mk_str(Vm *vm, const char *p, size_t len)
{
    uint32_t off = len <= SC_HEAP_MAX ? vm_new_str(vm, (uint32_t)len) : 0;
    if (!off) {
        vm_rt_err(vm, "out of memory");
        return v_nil();
    }
    if (len)
        memcpy(STRP(vm, off), p, len);
    return v_obj(V_STR, off);
}

/* New array of `n` elements, all set to `fill` (which must be rooted by the
 * caller). On failure: runtime error, nil. */
Val vm_mk_arr(Vm *vm, int32_t n, Val fill)
{
    if (n < 0 || n > SC_ARR_MAX) {
        vm_rt_err(vm, "array size %d out of range", (int)n);
        return v_nil();
    }
    uint32_t off = vm_alloc(vm, B_ARR, sizeof(Arr));
    if (!off) {
        vm_rt_err(vm, "out of memory");
        return v_nil();
    }
    Arr *a = ARRP(vm, off);
    a->buf = 0;
    a->gray = 0;
    if (n > 0) {
        vm->tmp[1] = v_obj(V_ARR, off);       /* keep the array alive while its buffer is allocated */
        uint32_t b = vm_alloc(vm, B_BUF, (uint32_t)n * (uint32_t)sizeof(Val));
        vm->tmp[1] = v_nil();
        if (!b) {
            vm_rt_err(vm, "out of memory");
            return v_nil();
        }
        BLK(vm, b)->aux = (uint32_t)n;
        Val *e = BUFP(vm, b);
        for (int32_t i = 0; i < n; i++)
            e[i] = fill;
        a->buf = b;
        BLK(vm, off)->aux = (uint32_t)n;
    }
    return v_obj(V_ARR, off);
}

/* Appends `v` to the array at `off`, doubling its buffer when it is full
 * (first buffer: 4 elements). The array must be rooted by the caller. */
void vm_arr_push(Vm *vm, uint32_t off, Val v)
{
    Arr *a = ARRP(vm, off);
    uint32_t len = BLK(vm, off)->aux, cap = a->buf ? BLK(vm, a->buf)->aux : 0;
    if (len >= cap) {
        uint32_t ncap = cap ? cap * 2 : 4;
        if (ncap > SC_ARR_MAX)
            ncap = SC_ARR_MAX;
        if (len >= ncap) {
            vm_rt_err(vm, "array too large");
            return;
        }
        vm->tmp[1] = v;
        uint32_t b = vm_alloc(vm, B_BUF, ncap * (uint32_t)sizeof(Val));
        vm->tmp[1] = v_nil();
        if (!b) {
            vm_rt_err(vm, "out of memory");
            return;
        }
        BLK(vm, b)->aux = ncap;
        if (len)
            memcpy(BUFP(vm, b), BUFP(vm, a->buf), len * sizeof(Val));
        a->buf = b;
    }
    BUFP(vm, a->buf)[len] = v;
    BLK(vm, off)->aux = len + 1;
}

/* Writes the text of a value to `out` (not NUL-terminated) and returns its
 * length. `out` may be NULL to measure only. Arrays are shown one level
 * deep: `top` is false for the elements, where an array becomes "[...]". */
static size_t fmt_val(Vm *vm, Val v, char *out, bool top)
{
    char nb[16];
    size_t n = 0;
    switch (v.t) {
    case V_INT:
        n = (size_t)snprintf(nb, sizeof nb, "%d", (int)v.u.i);
        if (out)
            memcpy(out, nb, n);
        return n;
    case V_STR:
        n = STRLEN(vm, v.u.o);
        if (out)
            memcpy(out, STRP(vm, v.u.o), n);
        return n;
    case V_ARR:
        if (!top) {
            if (out)
                memcpy(out, "[...]", 5);
            return 5;
        }
        if (out)
            out[0] = '[';
        n = 1;
        for (uint32_t i = 0, len = BLK(vm, v.u.o)->aux; i < len; i++) {
            if (i) {
                if (out)
                    memcpy(out + n, ", ", 2);
                n += 2;
            }
            n += fmt_val(vm, BUFP(vm, ARRP(vm, v.u.o)->buf)[i], out ? out + n : NULL, false);
        }
        if (out)
            out[n] = ']';
        return n + 1;
    default:
        if (out)
            memcpy(out, "nil", 3);
        return 3;
    }
}

/* The value as a string value (a string is returned as it is). `v` must be
 * rooted by the caller. On failure: runtime error, nil. */
Val vm_to_str(Vm *vm, Val v)
{
    if (v.t == V_STR)
        return v;
    size_t n = fmt_val(vm, v, NULL, true);
    uint32_t off = n <= SC_HEAP_MAX ? vm_new_str(vm, (uint32_t)n) : 0;
    if (!off) {
        vm_rt_err(vm, "out of memory");
        return v_nil();
    }
    fmt_val(vm, v, STRP(vm, off), true);
    return v_obj(V_STR, off);
}

/* The text of `a` followed by the text of `b`, as a new string. Both must be
 * on the VM stack. On failure: runtime error, nil. */
Val vm_concat(Vm *vm, Val a, Val b)
{
    Val r = v_nil();
    vm->tmp[0] = vm_to_str(vm, a);
    if (!vm->stop)
        vm->tmp[1] = vm_to_str(vm, b);
    if (!vm->stop) {
        uint32_t la = STRLEN(vm, vm->tmp[0].u.o), lb = STRLEN(vm, vm->tmp[1].u.o);
        uint32_t off = vm_new_str(vm, la + lb);
        if (!off) {
            vm_rt_err(vm, "out of memory");
        } else {
            memcpy(STRP(vm, off), STRP(vm, vm->tmp[0].u.o), la);
            memcpy(STRP(vm, off) + la, STRP(vm, vm->tmp[1].u.o), lb);
            r = v_obj(V_STR, off);
        }
    }
    vm->tmp[0] = vm->tmp[1] = v_nil();
    return r;
}

/* The == operator: same type and same number / same text / same array
 * object. nil equals nil. */
bool vm_val_eq(Vm *vm, Val a, Val b)
{
    if (a.t != b.t)
        return false;
    if (a.t == V_INT)
        return a.u.i == b.u.i;
    if (a.t == V_STR) {
        uint32_t n = STRLEN(vm, a.u.o);
        return n == STRLEN(vm, b.u.o) && !memcmp(STRP(vm, a.u.o), STRP(vm, b.u.o), n);
    }
    if (a.t == V_ARR)
        return a.u.o == b.u.o;
    return true;
}
