/* BlackDeck - script engine: built-in functions.
 *
 * The table of the built-in functions (name and argument count, checked at
 * compile time), the dispatcher called by the interpreter for OP_BUILTIN,
 * and the built-ins that deal with the console, the keyboard, time, files
 * and sound. The drawing built-ins are in vm_draw.c; numbers, strings and
 * arrays are in vm_data.c.
 *
 * Calling convention of every built-in: the arguments a[0..n) are still on
 * the VM stack (so they are GC roots), n is already checked against the
 * table, the types are not. The return value is the result of the call
 * (nil for functions that have none). After an error (vm->stop set) the
 * result is ignored.
 */
#include "vm/vm_i.h"

#define INPUT_MAX      100                    /* characters input() accepts */
#define INPUT_MIN_COLS 8                      /* input() starts a new line if less room is left */
#define SLEEP_MAX_MS   3600000                /* longest sleep(): one hour */
#define BEEP_HZ_MIN    20
#define BEEP_HZ_MAX    20000
#define BEEP_MS_MAX    2000

/* Built-in functions in BI_* order: name, minimum and maximum argument count. */
const BuiltinInfo vm_bi_tab[BI_COUNT] = {
    { "print", 0, SC_ARGS }, { "write", 0, SC_ARGS }, { "cls", 0, 0 }, { "at", 2, 2 }, { "color", 1, 1 },
    { "input", 0, 1 }, { "key", 0, 0 }, { "inkey", 0, 0 }, { "tx", 0, 0 }, { "ty", 0, 0 },
    { "screen", 1, 1 }, { "rect", 5, 5 }, { "box", 5, 5 }, { "pix", 3, 3 }, { "line", 5, 5 },
    { "circle", 4, 4 }, { "disc", 4, 4 }, { "text", 4, 5 }, { "rgb", 3, 3 },
    { "sleep", 1, 1 }, { "ticks", 0, 0 }, { "clock", 1, 1 }, { "awake", 0, 0 }, { "rnd", 1, 1 },
    { "abs", 1, 1 }, { "min", 2, 2 }, { "max", 2, 2 },
    { "len", 1, 1 }, { "str", 1, 1 }, { "num", 1, 1 }, { "chr", 1, 1 }, { "sub", 2, 3 }, { "find", 2, 3 },
    { "type", 1, 1 }, { "array", 1, 2 }, { "push", 2, 2 }, { "pop", 1, 1 },
    { "load", 1, 1 }, { "save", 2, 2 }, { "beep", 2, 2 }, { "exit", 0, 0 },
};

/* print(...) / write(...): the text of every argument, one after the other;
 * print adds a line break. */
static void bi_print(Vm *vm, int id, Val *a, int n)
{
    for (int i = 0; i < n && !vm->stop; i++) {
        if (a[i].t == V_STR) {
            vm_con_write(vm, STRP(vm, a[i].u.o), STRLEN(vm, a[i].u.o));
        } else {
            vm->tmp[0] = vm_to_str(vm, a[i]);
            if (!vm->stop)
                vm_con_write(vm, STRP(vm, vm->tmp[0].u.o), STRLEN(vm, vm->tmp[0].u.o));
            vm->tmp[0] = v_nil();
        }
    }
    if (id == BI_PRINT)
        vm_con_write(vm, "\n", 1);
}

/* The line editor of input(): a field from the cursor to the end of the
 * row, scrolling sideways when the text is longer. ENTER or the trackball
 * click confirm and give the text as a string, ESC gives nil. */
static Val bi_input(Vm *vm)
{
    char buf[INPUT_MAX];
    int len = 0, k;
    if (COLS - vm->cx < INPUT_MIN_COLS)
        vm_con_cell(vm, '\n');
    if (vm->cy >= CON_ROWS(vm)) {
        vm_con_scroll(vm);
        vm->cy = CON_ROWS(vm) - 1;
    }
    int fx = vm->cx, fw = COLS - fx, row = CON_ROW0(vm) + vm->cy;    /* field column, width, row */
    for (;;) {
        /* show the tail of the text, with the cursor block after it */
        int start = len > fw - 1 ? len - (fw - 1) : 0;
        for (int i = 0; i < fw; i++) {
            int idx = start + i;
            tui_char(fx + i, row, idx < len ? (unsigned char)buf[idx] : ' ', idx == len ? A_HINV : vm->attr);
        }
        k = vm_read_key(vm, true);
        if (vm->stop)
            return v_nil();
        if (k == K_ENTER || k == K_OK || k == K_ESC)
            break;
        if (k == K_BKSP) {
            if (len)
                len--;
        } else if (k >= 0x20 && k < 0x7F && len < (int)sizeof buf) {
            buf[len++] = (char)k;
        }
    }
    /* redraw without the cursor and move to the next line */
    int start = len > fw ? len - fw : 0;
    for (int i = 0; i < fw; i++)
        tui_char(fx + i, row, start + i < len ? (unsigned char)buf[start + i] : ' ', vm->attr);
    vm_con_cell(vm, '\n');
    return k == K_ESC ? v_nil() : vm_mk_str(vm, buf, (size_t)len);
}

/* sleep(ms): waits, queueing the keys that arrive meanwhile. A stop key
 * ends the wait at once. */
static Val bi_sleep(Vm *vm, int id, Val *a)
{
    ARG_INT(0);
    uint32_t ms = (uint32_t)clampi(a[0].u.i, 0, SLEEP_MAX_MS), t0 = hal_ms(), elapsed = 0;
    do {
        int k = in_get_ex((int)(ms - elapsed), IN_KEEP_QUIT_CHORD);
        vm->last_poll = hal_ms();
        if (!vm_take_key(vm, k))
            break;
        elapsed = hal_ms() - t0;
    } while (elapsed < ms);
    return v_nil();
}

/* clock(field): local time. 0 hour, 1 minute, 2 second, 3 day, 4 month,
 * 5 year, 6 day of the week (0 = Sunday). */
static Val bi_clock(Vm *vm, int id, Val *a)
{
    ARG_INT(0);
    time_t now = time(NULL);
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    localtime_r(&now, &tm);
    const int f[7] = { tm.tm_hour, tm.tm_min, tm.tm_sec, tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900,
                       tm.tm_wday };
    if (a[0].u.i < 0 || a[0].u.i > 6) {
        vm_rt_err(vm, "clock(): field must be 0..6");
        return v_nil();
    }
    return v_int(f[a[0].u.i]);
}

/* Runs the built-in function `id` (BI_*) with the arguments a[0..n) and
 * returns its result. */
Val vm_builtin(Vm *vm, int id, Val *a, int n)
{
    Val r = v_nil();
    switch (id) {
    /* ---- console and keyboard */
    case BI_PRINT:
    case BI_WRITE:
        bi_print(vm, id, a, n);
        break;
    case BI_CLS:
        vm_con_clear(vm);
        break;
    case BI_AT:
        ARG_INT(0);
        ARG_INT(1);
        vm->cx = clampi(a[0].u.i, 0, COLS - 1);
        vm->cy = clampi(a[1].u.i, 0, CON_ROWS(vm) - 1);
        break;
    case BI_COLOR:
        ARG_INT(0);
        vm->attr = clampi(a[0].u.i, A_NORM, A_DINV);
        break;
    case BI_INPUT:
        if (n) {                              /* prompt */
            vm->tmp[0] = vm_to_str(vm, a[0]);
            if (vm->stop)
                break;
            vm_con_write(vm, STRP(vm, vm->tmp[0].u.o), STRLEN(vm, vm->tmp[0].u.o));
            vm->tmp[0] = v_nil();
        }
        r = bi_input(vm);
        break;
    case BI_KEY:
        r = v_int(vm_read_key(vm, true));
        break;
    case BI_INKEY:
        r = v_int(vm_read_key(vm, false));
        break;
    case BI_TX:                               /* last touch position, in the app's coordinates */
        r = v_int(in_tx);
        break;
    case BI_TY:
        r = v_int(in_ty - VIEW_Y0(vm));
        break;
    case BI_SCREEN:                           /* 1 = whole display, 0 = with title and hint bars */
        ARG_INT(0);
        vm->full = a[0].u.i != 0;
        if (vm->full) {
            ui_nobar();
            gfx_clear(T.bg);
        } else {
            ui_frame(vm->title, "^q:quit");
        }
        vm->cx = vm->cy = 0;
        vm->attr = A_NORM;
        vm->drew = true;
        break;

    /* ---- graphics */
    case BI_RECT:
    case BI_BOX:
    case BI_PIX:
    case BI_LINE:
    case BI_CIRCLE:
    case BI_DISC:
    case BI_TEXT:
    case BI_RGB:
        r = vm_bi_draw(vm, id, a, n);
        break;

    /* ---- numbers, strings, arrays */
    case BI_RND:
    case BI_ABS:
    case BI_MIN:
    case BI_MAX:
    case BI_LEN:
    case BI_STR:
    case BI_NUM:
    case BI_CHR:
    case BI_SUB:
    case BI_FIND:
    case BI_TYPE:
    case BI_ARRAY:
    case BI_PUSH:
    case BI_POP:
        r = vm_bi_data(vm, id, a, n);
        break;

    /* ---- time, files, sound */
    case BI_SLEEP:
        r = bi_sleep(vm, id, a);
        break;
    case BI_TICKS:                            /* milliseconds since boot, never negative */
        r = v_int((int32_t)(hal_ms() & 0x7FFFFFFF));
        break;
    case BI_CLOCK:
        r = bi_clock(vm, id, a);
        break;
    case BI_AWAKE:                            /* counts as user activity: the screen stays on */
        in_activity();
        break;
    case BI_LOAD: {                           /* file contents as a string, nil if it cannot be read */
        ARG_STR(0);
        size_t len = 0;
        char *d = fs_read_all(STRP(vm, a[0].u.o), &len, SC_SRC_MAX);
        if (d) {
            r = vm_mk_str(vm, d, len);
            free(d);
        }
        break;
    }
    case BI_SAVE:                             /* writes the text of a[1]; 1 = written, 0 = failed */
        ARG_STR(0);
        vm->tmp[0] = vm_to_str(vm, a[1]);
        if (vm->stop)
            break;
        r = v_int(fs_write_all(STRP(vm, a[0].u.o), STRP(vm, vm->tmp[0].u.o), STRLEN(vm, vm->tmp[0].u.o)));
        vm->tmp[0] = v_nil();
        break;
    case BI_BEEP:                             /* beep(hz, ms) */
        ARG_INT(0);
        ARG_INT(1);
        if (a[1].u.i > 0)
            sys_beep(clampi(a[0].u.i, BEEP_HZ_MIN, BEEP_HZ_MAX), clampi(a[1].u.i, 1, BEEP_MS_MAX));
        break;
    case BI_EXIT:
        vm->stop = ST_EXIT;
        break;
    }
    return r;
}
