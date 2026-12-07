/* BlackDeck - script engine: pixel graphics built-ins.
 *
 * rect, box, pix, line, circle, disc, text and rgb. The app draws in its own
 * coordinates: (0, 0) is the top-left corner of its part of the screen, which
 * is W x H pixels (see VIEW_Y0 / VIEW_H in vm_i.h). Everything is clipped to
 * that area, whatever numbers the program passes.
 */
#include "vm/vm_i.h"

/* Coordinates and sizes are limited to this range before they are used, so
 * that the arithmetic of the drawing routines cannot overflow. It is far
 * larger than the screen, so the limit is never visible. */
#define PX_MAX          4095
#define PXC(v)          clampi(v, -PX_MAX, PX_MAX)
#define RADIUS_MAX      2047                  /* largest circle radius, pixels */
#define LINE_MAX_PIXELS 20000                 /* safety bound of the line loop */

/* Filled rectangle clipped to the app's area. Accepts any 32-bit values. */
static void px_fill(Vm *vm, int32_t x, int32_t y, int32_t w, int32_t h, color_t c)
{
    int64_t x1 = (int64_t)x + w, y1 = (int64_t)y + h;
    int vh = VIEW_H(vm);
    if (w <= 0 || h <= 0 || x >= LCD_W || y >= vh || x1 <= 0 || y1 <= 0)
        return;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x1 > LCD_W)
        x1 = LCD_W;
    if (y1 > vh)
        y1 = vh;
    vm->pollctr -= (int)(((x1 - x) * (y1 - y)) >> 12);   /* big fills bring the next poll closer */
    gfx_fill(x, y + VIEW_Y0(vm), (int)x1 - x, (int)y1 - y, c);
}

/* One pixel, ignored if it is outside the app's area. */
static void px_set(Vm *vm, int x, int y, color_t c)
{
    if (x >= 0 && x < LCD_W && y >= 0 && y < VIEW_H(vm))
        gfx_pixel(x, y + VIEW_Y0(vm), c);
}

/* Line from (x0, y0) to (x1, y1), both ends included (Bresenham). */
static void px_line(Vm *vm, int x0, int y0, int x1, int y1, color_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int guard = 0; guard < LINE_MAX_PIXELS; guard++) {
        px_set(vm, x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* Circle of radius r around (cx, cy): outline, or filled with `fill`
 * (midpoint algorithm, the eight octants are drawn by symmetry). */
static void px_circle(Vm *vm, int cx, int cy, int r, color_t c, bool fill)
{
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        if (fill) {
            px_fill(vm, cx - x, cy + y, 2 * x + 1, 1, c);
            px_fill(vm, cx - x, cy - y, 2 * x + 1, 1, c);
            px_fill(vm, cx - y, cy + x, 2 * y + 1, 1, c);
            px_fill(vm, cx - y, cy - x, 2 * y + 1, 1, c);
        } else {
            px_set(vm, cx + x, cy + y, c);
            px_set(vm, cx - x, cy + y, c);
            px_set(vm, cx + x, cy - y, c);
            px_set(vm, cx - x, cy - y, c);
            px_set(vm, cx + y, cy + x, c);
            px_set(vm, cx - y, cy + x, c);
            px_set(vm, cx + y, cy - x, c);
            px_set(vm, cx - y, cy - x, c);
        }
        y++;
        if (e < 0) {
            e += 2 * y + 1;
        } else {
            x--;
            e += 2 * (y - x) + 1;
        }
    }
}

/* text(x, y, v, fg [, bg]): the text of v at a pixel position. Characters
 * that do not fit entirely in the app's area are not drawn. */
static Val bi_text(Vm *vm, int id, Val *a, int n)
{
    ARG_INT(0);
    ARG_INT(1);
    ARG_INT(3);
    if (n > 4)
        ARG_INT(4);
    int x = PXC(a[0].u.i), y = PXC(a[1].u.i);
    color_t fg = (color_t)a[3].u.i, bg = n > 4 ? (color_t)a[4].u.i : T.bg;
    vm->tmp[0] = vm_to_str(vm, a[2]);
    if (vm->stop)
        return v_nil();
    const char *p = STRP(vm, vm->tmp[0].u.o), *e = p + STRLEN(vm, vm->tmp[0].u.o);
    bool yok = y >= 0 && y + FH <= VIEW_H(vm);
    for (; p < e && x < LCD_W; x += FW) {
        int adv, ch = utf8_dec(p, e, &adv);
        p += adv;
        if (yok && x >= 0 && x + FW <= LCD_W)
            gfx_char(x, y + VIEW_Y0(vm), ch, fg, bg);
    }
    vm->tmp[0] = v_nil();
    vm->drew = true;
    return v_nil();
}

/* The graphics built-ins; same convention as vm_builtin(). Colours are
 * RGB565 numbers, as made by rgb(). */
Val vm_bi_draw(Vm *vm, int id, Val *a, int n)
{
    Val r = v_nil();
    switch (id) {
    case BI_RECT:                             /* rect(x, y, w, h, colour): filled */
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        ARG_INT(3);
        ARG_INT(4);
        px_fill(vm, a[0].u.i, a[1].u.i, a[2].u.i, a[3].u.i, (color_t)a[4].u.i);
        vm->drew = true;
        break;
    case BI_BOX: {                            /* box(x, y, w, h, colour): outline */
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        ARG_INT(3);
        ARG_INT(4);
        int32_t x = PXC(a[0].u.i), y = PXC(a[1].u.i), w = PXC(a[2].u.i), h = PXC(a[3].u.i);
        color_t c = (color_t)a[4].u.i;
        if (w <= 0 || h <= 0)
            break;
        px_fill(vm, x, y, w, 1, c);
        px_fill(vm, x, y + h - 1, w, 1, c);
        px_fill(vm, x, y, 1, h, c);
        px_fill(vm, x + w - 1, y, 1, h, c);
        vm->drew = true;
        break;
    }
    case BI_PIX:                              /* pix(x, y, colour) */
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        px_set(vm, PXC(a[0].u.i), PXC(a[1].u.i), (color_t)a[2].u.i);
        vm->drew = true;
        break;
    case BI_LINE:                             /* line(x0, y0, x1, y1, colour) */
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        ARG_INT(3);
        ARG_INT(4);
        px_line(vm, PXC(a[0].u.i), PXC(a[1].u.i), PXC(a[2].u.i), PXC(a[3].u.i), (color_t)a[4].u.i);
        vm->drew = true;
        break;
    case BI_CIRCLE:                           /* circle / disc(x, y, radius, colour) */
    case BI_DISC:
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        ARG_INT(3);
        if (a[2].u.i >= 0) {
            px_circle(vm, PXC(a[0].u.i), PXC(a[1].u.i), clampi(a[2].u.i, 0, RADIUS_MAX), (color_t)a[3].u.i,
                      id == BI_DISC);
        }
        vm->drew = true;
        break;
    case BI_TEXT:
        r = bi_text(vm, id, a, n);
        break;
    case BI_RGB:                              /* rgb(r, g, b), each 0..255 -> colour */
        ARG_INT(0);
        ARG_INT(1);
        ARG_INT(2);
        r = v_int(RGB(clampi(a[0].u.i, 0, 255), clampi(a[1].u.i, 0, 255), clampi(a[2].u.i, 0, 255)));
        break;
    }
    return r;
}
