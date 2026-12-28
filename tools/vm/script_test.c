/* BlackDeck - script engine tests and fuzzer (host only, never part of the firmware).
 *
 * Build and run from the repository root:
 *
 *   cc -DSCRIPT_TEST -g -O1 -fsanitize=address,undefined -Icommons -Iflavours/tdeck -Itools/vm \
 *      tools/vm/script_*.c commons/vm/script.c commons/vm/vm_*.c \
 *      commons/core/gfx.c flavours/tdeck/app/font.c commons/core/text.c commons/core/util.c -o /tmp/script_test
 *   /tmp/script_test                      language suite
 *   /tmp/script_test fuzz N SEED DIR...   N mutated programs (seeds: suite + *.bda in DIRs)
 *   /tmp/script_test run FILE [keys] [budget]   run one file, print its output
 *                                         (in keys, '~' stands for ENTER)
 *
 * The engine (commons/vm/) is linked with the real framebuffer, font and text code;
 * the rest of the firmware it calls (display, keyboard, files, UI, sound) is
 * replaced by the stubs below, which script the input and capture the
 * output. -DSCRIPT_TEST enables the engine's test hooks (see the end of
 * commons/vm/vm_i.h): this file defines the variables behind them.
 *
 *   script_test.c    stubs, exec(), main
 *   script_suite.c   language suite
 *   script_fuzz.c    fuzzer
 */
#include "script_test.h"

/* ------------------------------------------------- engine test hooks */
long test_budget;
bool test_stress;
unsigned test_gc_runs;
uintptr_t test_sp_lo, test_sp_hi;
bool test_ran;
int test_stop;

/* ------------------------------------------------------------- stubs */
int in_tx, in_ty;
uint32_t t_ms;
int t_keypos;
char t_out[1 << 16], t_msg[600];
static const char *t_src;                     /* the program: contents of "/t.bda" */
static size_t t_srclen;
static const int *t_keys;                     /* scripted keys */
static int t_nkeys;
static size_t t_outlen;
static char *t_file;                          /* the one file scripts can save/load */
static size_t t_filelen;

/* Display: only checks that the engine never blits outside the screen. */
void hal_lcd_blit(int x, int y, int w, int h, const uint16_t *fb)
{
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > LCD_W || y + h > LCD_H) {
        fprintf(stderr, "BAD BLIT\n");
        abort();
    }
    (void)fb;
}

/* Clock: one millisecond passes at every reading. */
uint32_t hal_ms(void)
{
    return t_ms++;
}

void in_activity(void)
{
}

/* Sound: the engine must have clamped the arguments. */
void sys_beep(int hz, int ms)
{
    if (hz < 20 || hz > 20000 || ms < 1 || ms > 2000)
        abort();
}

void ui_nobar(void)
{
}

void ui_frame(const char *title, const char *hints)
{
    (void)title;
    (void)hints;
    gfx_fill(0, FH, LCD_W, LCD_H - 2 * FH, T.bg);
}

/* Message box: keeps the text for the checks. */
void ui_msg(const char *title, const char *fmt, ...)
{
    va_list ap;
    (void)title;
    va_start(ap, fmt);
    vsnprintf(t_msg, sizeof t_msg, fmt, ap);
    va_end(ap);
}

/* Keyboard: the scripted keys, then nothing. A timed wait just moves the
 * clock forward. */
int in_get_ex(int timeout_ms, int flags)
{
    (void)flags;
    return in_get(timeout_ms);
}
int in_get(int timeout_ms)
{
    gfx_flush();
    if (t_keypos < t_nkeys)
        return t_keys[t_keypos++];
    if (timeout_ms < 0)
        return K_QUIT;                        /* nobody is going to press anything */
    t_ms += (uint32_t)timeout_ms;
    return K_NONE;
}

const char *fs_base(const char *path)
{
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

FILE *fs_open(const char *vpath, const char *mode)
{
    (void)vpath;
    (void)mode;
    return NULL;
}

/* Files: "/t.bda" is the program under test, "/sd/t.txt" is the one data
 * file programs can write and read back; nothing else exists. */
char *fs_read_all(const char *vpath, size_t *len, size_t max)
{
    const char *d = NULL;
    size_t n = 0;
    if (!strcmp(vpath, "/t.bda")) {
        d = t_src;
        n = t_srclen;
    } else if (!strcmp(vpath, "/sd/t.txt") && t_file) {
        d = t_file;
        n = t_filelen;
    }
    if (!d || n > max)
        return NULL;
    char *b = malloc(n + 1);
    memcpy(b, d, n);
    b[n] = 0;
    if (len)
        *len = n;
    return b;
}

bool fs_write_all(const char *vpath, const void *data, size_t len)
{
    if (strcmp(vpath, "/sd/t.txt"))
        return false;
    free(t_file);
    t_file = malloc(len + 1);
    memcpy(t_file, data, len);
    t_filelen = len;
    return true;
}

/* Engine hook: collects what the program prints (cut when t_out is full). */
void test_out(const char *p, size_t n)
{
    if (n > sizeof t_out - 1 - t_outlen)
        n = sizeof t_out - 1 - t_outlen;
    memcpy(t_out + t_outlen, p, n);
    t_outlen += n;
    t_out[t_outlen] = 0;
}

/* Runs the program src[0..len) with the given keys. Afterwards t_out holds
 * its output, t_msg the error message if any, and the test_* hook variables
 * tell how the run went. */
void exec(const char *src, size_t len, const int *keys, int nkeys)
{
    t_src = src;
    t_srclen = len;
    t_keys = keys;
    t_nkeys = nkeys;
    t_keypos = 0;
    t_outlen = 0;
    t_out[0] = 0;
    t_msg[0] = 0;
    test_ran = false;
    script_run("/t.bda");
}

/* -------------------------------------------------------------- main */

/* "run FILE [keys] [budget]": runs one file and prints its output. */
static int run_file(int argc, char **argv)
{
    static char buf[SC_SRC_MAX + 1];
    int keys[64], nk = 0;
    FILE *f = fopen(argv[2], "rb");
    if (!f) {
        perror(argv[2]);
        return 1;
    }
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    for (const char *k = argc > 3 ? argv[3] : ""; *k && nk < 64; k++)
        keys[nk++] = *k == '~' ? K_ENTER : *k;
    test_budget = argc > 4 ? atol(argv[4]) : 2000;
    exec(buf, n, keys, nk);
    printf("%s", t_out);
    if (t_msg[0])
        printf("\n[%s]\n", t_msg);
    return 0;
}

int main(int argc, char **argv)
{
    int rc;
    gfx_init();
    gfx_set_font(0);
    if (argc >= 3 && !strcmp(argv[1], "run")) {
        rc = run_file(argc, argv);
        if (rc)
            return rc;
    } else if (argc >= 3 && !strcmp(argv[1], "fuzz")) {
        rc = run_fuzz(atoi(argv[2]), argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 0) : 1, argc > 4 ? argc - 4 : 0,
                      argv + 4);
    } else {
        rc = run_suite();
    }
    free(t_file);
    free(gfx_fb);
    return rc;
}
