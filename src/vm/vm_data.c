/* BlackDeck - script engine: number, string and array built-ins.
 *
 * rnd, abs, min, max, len, str, num, chr, sub, find, type, array, push, pop.
 * Same calling convention as vm_builtin() (see vm_builtin.c).
 */
#include "vm/vm_i.h"

#define FIND_PATTERN_MAX 64                   /* longest pattern find() accepts, bytes */

/* Unicode code points of chr(128..159): the BlackDeck symbols (box drawing,
 * blocks, shades, arrows, bullets). */
static const uint16_t sym_cp[32] = {
    0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518, 0x251C, 0x2524, 0x252C, 0x2534, 0x253C,
    0x2550, 0x2588, 0x2580, 0x2584, 0x258C, 0x2590, 0x2591, 0x2592, 0x2593, 0x2190, 0x2191,
    0x2192, 0x2193, 0x2022, 0x25B6, 0x25C0, 0x25B2, 0x25BC, 0x25A0, 0x2026, 0x2713
};

/* num(v): a number is returned as it is; a string holding a decimal integer
 * (optional sign, blanks around it allowed) gives that number, limited to
 * the int32 range; anything else gives nil. */
static Val bi_num(Vm *vm, Val v)
{
    if (v.t == V_INT)
        return v;
    if (v.t != V_STR)
        return v_nil();
    const char *p = STRP(vm, v.u.o), *e = p + STRLEN(vm, v.u.o);
    int64_t n = 0;
    bool neg = false;
    while (p < e && (*p == ' ' || *p == '\t'))
        p++;
    if (p < e && (*p == '-' || *p == '+'))
        neg = *p++ == '-';
    if (p >= e || !is_dig((unsigned char)*p))
        return v_nil();
    for (; p < e && is_dig((unsigned char)*p); p++) {
        if (n < 4000000000LL)                 /* enough to saturate, cannot overflow int64 */
            n = n * 10 + (*p - '0');
    }
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        p++;
    if (p < e)
        return v_nil();
    if (neg)
        n = -n;
    return v_int(n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : (int32_t)n);
}

/* chr(code): one-character string. 0..127 is ASCII, 128..159 are the
 * BlackDeck symbols, 160..255 is Latin-1; the string holds the UTF-8
 * encoding of the character. */
static Val bi_chr(Vm *vm, int id, Val *a)
{
    ARG_INT(0);
    int ch = a[0].u.i;
    char b[3];
    if (ch < 0 || ch > 255) {
        vm_rt_err(vm, "chr(): code must be 0..255");
        return v_nil();
    }
    if (ch < 0x80) {
        b[0] = (char)ch;
        return vm_mk_str(vm, b, 1);
    }
    int cp = ch < 0xA0 ? sym_cp[ch - 0x80] : ch;
    if (cp < 0x800) {                         /* two-byte UTF-8 sequence */
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        return vm_mk_str(vm, b, 2);
    }
    b[0] = (char)(0xE0 | (cp >> 12));         /* three-byte UTF-8 sequence */
    b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    b[2] = (char)(0x80 | (cp & 0x3F));
    return vm_mk_str(vm, b, 3);
}

/* sub(s, i [, count]): `count` bytes of s from position i, or up to the end.
 * Positions and counts outside the string are brought back inside. */
static Val bi_sub(Vm *vm, int id, Val *a, int n)
{
    ARG_STR(0);
    ARG_INT(1);
    if (n > 2)
        ARG_INT(2);
    int32_t len = (int32_t)STRLEN(vm, a[0].u.o);
    int32_t i = clampi(a[1].u.i, 0, len), cnt = n > 2 ? clampi(a[2].u.i, 0, len - i) : len - i;
    uint32_t off = vm_new_str(vm, (uint32_t)cnt);
    if (!off) {
        vm_rt_err(vm, "out of memory");
        return v_nil();
    }
    memcpy(STRP(vm, off), STRP(vm, a[0].u.o) + i, (size_t)cnt);
    return v_obj(V_STR, off);
}

/* find(s, pattern [, from]): position of the first occurrence of the
 * pattern in s at or after `from`, -1 if there is none. */
static Val bi_find(Vm *vm, int id, Val *a, int n)
{
    ARG_STR(0);
    ARG_STR(1);
    if (n > 2)
        ARG_INT(2);
    int32_t len = (int32_t)STRLEN(vm, a[0].u.o), pl = (int32_t)STRLEN(vm, a[1].u.o);
    const char *h = STRP(vm, a[0].u.o), *pat = STRP(vm, a[1].u.o);
    if (pl > FIND_PATTERN_MAX) {
        vm_rt_err(vm, "find(): pattern too long (max %d)", FIND_PATTERN_MAX);
        return v_nil();
    }
    for (int32_t i = n > 2 ? clampi(a[2].u.i, 0, len) : 0; i + pl <= len; i++) {
        if (!memcmp(h + i, pat, (size_t)pl))
            return v_int(i);
    }
    return v_int(-1);
}

/* The number, string and array built-ins; same convention as vm_builtin(). */
Val vm_bi_data(Vm *vm, int id, Val *a, int n)
{
    Val r = v_nil();
    switch (id) {
    /* ---- numbers */
    case BI_RND:                              /* rnd(n): 0..n-1, 0 if n <= 0 */
        ARG_INT(0);
        r = v_int(a[0].u.i > 0 ? (int32_t)(bd_rand() % (uint32_t)a[0].u.i) : 0);
        break;
    case BI_ABS:                              /* wraps for the most negative number */
        ARG_INT(0);
        r = v_int(a[0].u.i < 0 ? (int32_t)(0u - (uint32_t)a[0].u.i) : a[0].u.i);
        break;
    case BI_MIN:
        ARG_INT(0);
        ARG_INT(1);
        r = v_int(MIN(a[0].u.i, a[1].u.i));
        break;
    case BI_MAX:
        ARG_INT(0);
        ARG_INT(1);
        r = v_int(MAX(a[0].u.i, a[1].u.i));
        break;

    /* ---- strings */
    case BI_LEN:                              /* bytes of a string, elements of an array */
        if (a[0].t == V_STR)
            r = v_int((int32_t)STRLEN(vm, a[0].u.o));
        else if (a[0].t == V_ARR)
            r = v_int((int32_t)BLK(vm, a[0].u.o)->aux);
        else
            vm_rt_err(vm, "len(): needs a string or an array, not %s", vm_type_name(a[0].t));
        break;
    case BI_STR:
        r = vm_to_str(vm, a[0]);
        break;
    case BI_NUM:
        r = bi_num(vm, a[0]);
        break;
    case BI_CHR:
        r = bi_chr(vm, id, a);
        break;
    case BI_SUB:
        r = bi_sub(vm, id, a, n);
        break;
    case BI_FIND:
        r = bi_find(vm, id, a, n);
        break;
    case BI_TYPE: {                           /* "number", "string", "array" or "nil" */
        const char *t = vm_type_name(a[0].t);
        r = vm_mk_str(vm, t, strlen(t));
        break;
    }

    /* ---- arrays */
    case BI_ARRAY:                            /* array(n [, fill]): n elements, 0 by default */
        ARG_INT(0);
        r = vm_mk_arr(vm, a[0].u.i, n > 1 ? a[1] : v_int(0));
        break;
    case BI_PUSH:                             /* push(arr, v): append */
        ARG_ARR(0);
        vm_arr_push(vm, a[0].u.o, a[1]);
        break;
    case BI_POP: {                            /* pop(arr): remove and return the last element */
        ARG_ARR(0);
        uint32_t len = BLK(vm, a[0].u.o)->aux;
        if (!len) {
            vm_rt_err(vm, "pop(): the array is empty");
            break;
        }
        r = BUFP(vm, ARRP(vm, a[0].u.o)->buf)[len - 1];
        BLK(vm, a[0].u.o)->aux = len - 1;
        break;
    }
    }
    return r;
}
