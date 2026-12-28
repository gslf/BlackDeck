/* BlackDeck - script engine for installable apps (.bda, see docs/APPS.md).
 *
 * The public side of the engine: reading the header comments of an app
 * (name, description, ...) for the app list, and script_run(), which loads,
 * compiles and runs one app. The compiler and the virtual machine are in
 * the vm_*.c files of this folder; vm_i.h has the overview.
 */
#include "vm/vm_i.h"

#define META_SCAN_MAX 2048                    /* the header is searched in the first bytes only */
#define META_READ_MAX 1024                    /* bytes of the file script_meta_load() reads */

/* ------------------------------------------------------------------- meta */

/* If the comment text q..eol is "key: value" for one of the header keys
 * (case-insensitive, blanks around the ':' allowed), stores the value in
 * the matching field of *m: trimmed, cut to the field size without
 * splitting a UTF-8 sequence, control characters replaced by spaces. */
static void meta_field(const char *q, const char *eol, script_meta_t *m)
{
    static const char *const keys[] = { "name", "desc", "author", "version" };
    char *dst[] = { m->name, m->desc, m->author, m->version };
    const size_t cap[] = { sizeof m->name, sizeof m->desc, sizeof m->author, sizeof m->version };
    for (int i = 0; i < 4; i++) {
        size_t kl = strlen(keys[i]), j;
        if ((size_t)(eol - q) <= kl)
            continue;
        for (j = 0; j < kl && (q[j] | 32) == keys[i][j]; j++)     /* | 32: lower case */
            ;
        if (j < kl)
            continue;
        const char *v = q + kl;
        while (v < eol && (*v == ' ' || *v == '\t'))
            v++;
        if (v >= eol || *v != ':')
            continue;
        v++;
        while (v < eol && (*v == ' ' || *v == '\t'))
            v++;
        const char *ve = eol;
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r'))
            ve--;
        size_t n = MIN((size_t)(ve - v), cap[i] - 1);
        /* keep UTF-8 whole: do not cut in the middle of a sequence */
        while (n > 0 && n < (size_t)(ve - v) && ((unsigned char)v[n] & 0xC0) == 0x80)
            n--;
        memcpy(dst[i], v, n);
        dst[i][n] = 0;
        for (char *d = dst[i]; *d; d++) {
            if ((unsigned char)*d < 0x20)
                *d = ' ';
        }
        break;
    }
}

/* Parses the header comments at the top of a .bda source (see script.h).
 * The header is the run of comment and blank lines before the first line of
 * code. Missing fields are left empty. `src` need not be NUL-terminated. */
void script_meta_parse(const char *src, size_t len, script_meta_t *m)
{
    const char *p = src, *e = src + MIN(len, (size_t)META_SCAN_MAX);
    memset(m, 0, sizeof *m);
    while (p < e) {
        const char *eol = memchr(p, '\n', (size_t)(e - p));
        if (!eol)
            eol = e;
        const char *q = p;
        while (q < eol && (*q == ' ' || *q == '\t' || *q == '\r'))
            q++;
        if (q < eol && *q != '#')             /* header ends at the first code line */
            break;
        if (q < eol) {
            q++;                              /* skip the '#' and the blanks after it */
            while (q < eol && (*q == ' ' || *q == '\t'))
                q++;
            meta_field(q, eol, m);
        }
        p = eol + 1;
    }
}

/* Reads the header of the app file `vpath` (its first 1 KB). False, with
 * *m empty, if the file cannot be opened. */
bool script_meta_load(const char *vpath, script_meta_t *m)
{
    char buf[META_READ_MAX];
    memset(m, 0, sizeof *m);
    FILE *f = fs_open(vpath, "rb");
    if (!f)
        return false;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    script_meta_parse(buf, n, m);
    return true;
}

/* -------------------------------------------------------------------- run */

/* Frees an engine state and everything it owns. NULL is allowed. */
static void s_free(Vm *vm)
{
    if (!vm)
        return;
    if (vm->heap)
        UNPOISON(vm->heap, vm->heap_size);
#ifdef SCRIPT_TEST
    test_gc_runs = vm->gc_runs;
    test_stop = vm->stop;
#endif
    free(vm->heap);
    free(vm->stack);
    free(vm->code);
    free(vm->lines);
    free(vm);
}

/* Allocates an engine state: the operand stack and the largest script heap
 * the system can give, halving from SC_HEAP_MAX down to SC_HEAP_MIN. NULL
 * if there is not enough memory. */
static Vm *s_new(void)
{
    Vm *vm = calloc(1, sizeof *vm);
    if (!vm)
        return NULL;
    vm->stack = malloc(SC_STACK * sizeof(Val));
    for (uint32_t sz = SC_HEAP_MAX; !vm->heap && sz >= SC_HEAP_MIN; sz /= 2) {
        vm->heap = malloc(sz);
        vm->heap_size = sz;
    }
    if (!vm->stack || !vm->heap) {
        s_free(vm);
        return NULL;
    }
    vm->top = 8;                              /* offset 0 means "none" */
    POISON(vm->heap + 8, vm->heap_size - 8);
    vm->tmp[0] = vm->tmp[1] = v_nil();
#ifdef SCRIPT_TEST
    vm->budget = test_budget;
    vm->gc_stress = test_stress;
#endif
    return vm;
}

/* Sets the title shown while the app runs: the `# name:` of its header, or
 * the file name without extension; in upper case (ASCII letters only). */
static void s_title(Vm *vm, const char *vpath, const char *src, size_t len)
{
    script_meta_t m;
    script_meta_parse(src, len, &m);
    if (m.name[0]) {
        bd_strlcpy(vm->title, m.name, sizeof vm->title);
    } else {
        bd_strlcpy(vm->title, fs_base(vpath), sizeof vm->title);
        char *dot = strrchr(vm->title, '.');
        if (dot && dot != vm->title)
            *dot = 0;
    }
    for (char *p = vm->title; *p; p++) {
        if (*p >= 'a' && *p <= 'z')
            *p -= 32;
    }
}

/* Runs the app in the file `vpath` and returns when it ends, fails or is
 * stopped by the user. Compile and runtime errors are shown in a message
 * box with the line number. */
void script_run(const char *vpath)
{
    size_t len = 0;
    char *src = fs_read_all(vpath, &len, SC_SRC_MAX);
    if (!src) {
        ui_msg("APP", "Cannot read %s\n(missing, or larger than %d KB)", vpath, SC_SRC_MAX / 1024);
        return;
    }
#ifdef SCRIPT_TEST
    char probe = 0;                           /* top of the C stack the compiler will use */
    test_sp_hi = (uintptr_t)&probe;
#endif
    Vm *vm = s_new();
    if (!vm) {
        free(src);
        ui_msg("APP", "Not enough memory to run the app");
        return;
    }
    s_title(vm, vpath, src, len);
    bool ok = vm_compile(vm, src, len);
    free(src);                                /* nothing points into the source any more */
    if (!ok) {
        ui_msg(vm->title, "Error in %s\nline %d: %s", fs_base(vpath), vm->cerr_line, vm->cerr);
        s_free(vm);
        return;
    }
    ui_frame(vm->title, "^q:quit");
    vm->last_poll = hal_ms();
#ifdef SCRIPT_TEST
    test_ran = true;
#endif
    vm_run(vm);
    if (vm->stop == ST_ERR) {
        ui_msg(vm->title, "Error in %s\nline %d: %s", fs_base(vpath), vm_err_line(vm), vm->err);
    } else if (vm->stop == ST_RUN && vm->drew) {  /* ended by itself: leave the output readable */
        if (!vm->full)
            tui_textn(0, ROWS - 1, COLS, " program ended \xE2\x80\xA2 press a key", A_HINV);
        while (in_get(-1) == K_NONE)
            ;
    }
    s_free(vm);
}
