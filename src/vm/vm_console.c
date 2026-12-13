/* BlackDeck - script engine: text console and keyboard.
 *
 * The console is the character grid that print() / write() / input() use: a
 * cursor, a text attribute, automatic wrapping and scrolling. It covers the
 * screen between the title and hint bars, or all of it after screen(1) (see
 * the CON_ and VIEW_ macros in vm_i.h).
 *
 * The keyboard part keeps a small queue of the keys that arrive while the
 * program is busy, and is where the user's "stop the app" keys are caught:
 * trackball+Q, and K_QUIT sent by the system.
 */
#include "vm/vm_i.h"

#define BIG_WRITE 256                         /* bytes: above this a write may skip scrolled-away text */

/* ---------------------------------------------------------------- console */

/* Scrolls the console up by one text row and blanks the last row. */
void vm_con_scroll(Vm *vm)
{
    int y0 = CON_ROW0(vm) * FH, h = CON_ROWS(vm) * FH;
    memmove(gfx_fb + y0 * LCD_W, gfx_fb + (y0 + FH) * LCD_W, (size_t)(h - FH) * LCD_W * sizeof(uint16_t));
    gfx_fill(0, y0 + h - FH, LCD_W, FH, T.bg);
    gfx_dirty(0, y0, LCD_W, h);
}

/* Clears the app's part of the screen and homes the cursor. */
void vm_con_clear(Vm *vm)
{
    gfx_fill(0, VIEW_Y0(vm), LCD_W, VIEW_H(vm), T.bg);
    vm->cx = vm->cy = 0;
    vm->drew = true;
}

/* Writes one character (an 8-bit charset code, or '\n') at the cursor.
 *
 * The cursor may rest one row below the last one (cy == rows) after a line
 * break at the bottom: the scroll is put off until something is written
 * there, so that a text ending with '\n' does not waste the last row. */
void vm_con_cell(Vm *vm, int ch)
{
    int rows = CON_ROWS(vm);
    if (ch == '\n' || vm->cx >= COLS) {       /* at most one line stays pending */
        vm->cx = 0;
        if (vm->cy >= rows)
            vm_con_scroll(vm);
        else
            vm->cy++;
        if (ch == '\n')
            return;
    }
    if (vm->cy >= rows) {
        vm_con_scroll(vm);
        vm->cy = rows - 1;
    }
    tui_char(vm->cx++, CON_ROW0(vm) + vm->cy, ch, vm->attr);
}

/* Number of line advances the UTF-8 text p..e causes when written from
 * column x. Counting stops once `stop_at` advances are reached; `where`
 * (may be NULL) receives the position where it stopped. */
static size_t con_lines(const char *p, const char *e, int x, size_t stop_at, const char **where)
{
    size_t lines = 0;
    while (p < e) {
        int adv = 1;
        if (*p == '\n') {
            lines++;
            x = 0;
        } else {
            utf8_dec(p, e, &adv);
            if (x >= COLS) {
                lines++;
                x = 0;
                if (lines >= stop_at)
                    break;
            }
            x++;
        }
        p += adv;
        if (lines >= stop_at)
            break;
    }
    if (where)
        *where = p;
    return lines;
}

/* Writes n bytes of UTF-8 text to the console. */
void vm_con_write(Vm *vm, const char *p, size_t n)
{
    const char *e = p + n;
#ifdef SCRIPT_TEST
    test_out(p, n);
#endif
    vm->drew = true;
    vm->pollctr -= (int)(n >> 5 & 0xFFFF);    /* long texts bring the next poll closer */
    if (n > BIG_WRITE) {                      /* huge text: skip what would scroll away at once */
        size_t rows = (size_t)CON_ROWS(vm), total = con_lines(p, e, vm->cx, (size_t)-1, NULL);
        if (total > 2 * rows) {
            con_lines(p, e, vm->cx, total - rows, &p);
            vm_con_clear(vm);
        }
    }
    while (p < e) {
        int adv = 1, ch = '\n';
        if (*p != '\n')
            ch = utf8_dec(p, e, &adv);
        vm_con_cell(vm, ch);
        p += adv;
    }
}

/* ------------------------------------------------------------------- keys */

/* Handles a key that just arrived from in_get(): the stop keys end the
 * program, anything else is queued for key() / inkey() (dropped when the
 * queue is full). False = the program must stop. */
bool vm_take_key(Vm *vm, int k)
{
    if (k == K_NONE)
        return true;
    if (k == K_QUIT) {
        vm->stop = ST_QUIT;
        return false;
    }
    if (k == CHORD('q') || k == CHORD('Q')) {
        vm->stop = ST_ABORT;
        return false;
    }
    if (vm->kq_n < SC_KEYQ)
        vm->keyq[(vm->kq_h + vm->kq_n++) % SC_KEYQ] = k;
    return true;
}

/* Takes the oldest key out of the queue, K_NONE if it is empty. */
static int pop_key(Vm *vm)
{
    if (!vm->kq_n)
        return K_NONE;
    int k = vm->keyq[vm->kq_h];
    vm->kq_h = (vm->kq_h + 1) % SC_KEYQ;
    vm->kq_n--;
    return k;
}

/* Next key for the program: queued keys first, then the keyboard. With
 * `block` it waits for a key, otherwise it returns K_NONE if there is none.
 * Also K_NONE when a stop key arrived (vm->stop is set then). */
int vm_read_key(Vm *vm, bool block)
{
    for (;;) {
        if (vm->kq_n)
            break;
        int k = in_get_ex(block ? -1 : 0, IN_KEEP_QUIT_CHORD);
        vm->last_poll = hal_ms();
        if (!vm_take_key(vm, k))
            return K_NONE;
        if (!block)
            break;
    }
    int k = pop_key(vm);
    if (k)
        vm->drew = false;                     /* the user reacted to what is on screen */
    return k;
}

/* Called by the interpreter when its poll countdown runs out (every
 * SC_POLL_N backward jumps or calls, sooner after heavy work): looks at the
 * keyboard, at most once every SC_POLL_MS, so that a busy or endless program
 * can always be stopped. False = the program must stop. */
bool vm_poll(Vm *vm)
{
    vm->pollctr = SC_POLL_N;
#ifdef SCRIPT_TEST
    if (vm->budget > 0 && --vm->budget == 0) {
        vm->stop = ST_ABORT;
        return false;
    }
#endif
    uint32_t now = hal_ms();
    if (now - vm->last_poll < SC_POLL_MS)
        return true;
    vm->last_poll = now;
    return vm_take_key(vm, in_get_ex(0, IN_KEEP_QUIT_CHORD));
}
