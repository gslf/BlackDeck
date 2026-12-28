/* Keep the keys in a separate layer. The panel compositor reads only
 * damaged rows, leaving app pixels, screenshots and modal snapshots alone. */
#include "app/softkeys.h"

enum { DOCK, NAV, TYPE };
enum { NAV_KEY = 0x500, ABC, HIDE, MOVE, SHIFT, CTRL, GO, CAPS };
enum { STEP = 56, COL_COUNT = 14, MAX_ROWS = 5, DOCK_W = 480 };
static int mode, held, pressed;
static bool enabled, bottom, shift, ctrl, caps, captured, outside;
static uint32_t repeat;
static int context;
static uint16_t *layer;
static bool rebuild;
bool softkeys_drawing;
static int repaint[2]; /* released and newly pressed buttons */

static const int dock[] = {K_ESC, GO, NAV_KEY, ABC, MOVE};
static const int nav[] = {K_ESC, GO,      K_TAB, K_OK,    K_BKSP, K_LEFT, K_DOWN,
                          K_UP,  K_RIGHT, ' ',   K_ENTER, ABC,    MOVE,   HIDE};
static const int keyboard[MAX_ROWS][COL_COUNT] = {
    {'`', '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', K_BKSP},
    {K_TAB, 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\\'},
    {CTRL, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', K_ENTER, K_ENTER},
    {SHIFT, 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', K_UP, CAPS, K_ESC},
    {MOVE, HIDE, NAV_KEY, GO, ' ', ' ', ' ', ' ', ' ', K_OK, K_LEFT, K_DOWN, K_RIGHT, K_BKSP}};

/* Reserve space at boot before optional caches or the camera allocate PSRAM. */
bool softkeys_init(void)
{
    layer = malloc(LCD_W * STEP * MAX_ROWS * sizeof *layer);
    return layer != NULL;
}

static int height(void) { return mode == TYPE ? STEP * MAX_ROWS : STEP; }
static int origin(void) { return bottom ? LCD_H - height() : 0; }
static int width(void) { return mode == DOCK ? DOCK_W : LCD_W; }
static int left_edge(void) { return (LCD_W - width()) / 2; }
static int columns(void) { return mode == DOCK ? ARRAY_N(dock) : COL_COUNT; }
static int key_at(int row, int col)
{
    return mode == DOCK ? dock[col] : mode == NAV ? nav[col] : keyboard[row][col];
}

static int symbol(int key)
{
    if (key >= 'a' && key <= 'z')
        return shift != caps ? key - 'a' + 'A' : key;
    if (shift && key > 0 && key < 127) {
        const char *lower = "`1234567890-=[]\\;',./";
        const char *upper = "~!@#$%^&*()_+{}|:\"<>?";
        const char *p = strchr(lower, key);
        if (p)
            return upper[p - lower];
    }
    return key;
}

static const char *label(int key, char text[2])
{
    switch (key) {
    case K_ESC:
        return "Esc";
    case K_ENTER:
        return "Enter";
    case K_TAB:
        return "Tab";
    case K_BKSP:
        return "Bksp";
    case K_LEFT:
        return "Left";
    case K_DOWN:
        return "Down";
    case K_UP:
        return "Up";
    case K_RIGHT:
        return "Right";
    case K_OK:
        return "OK";
    case ' ':
        return "Space";
    case CTRL:
        return "Ctrl";
    case SHIFT:
        return "Shift";
    case CAPS:
        return "Caps";
    case MOVE:
        return "Move";
    case GO:
        return context & IN_KEEP_QUIT_CHORD ? "Quit" : context & IN_STREAM ? "Enter" : "GO";
    case NAV_KEY:
        return "Nav";
    case ABC:
        return "ABC";
    case HIDE:
        return "Hide";
    default:
        text[0] = (char)symbol(key);
        text[1] = 0;
        return text;
    }
}

static void invalidate(void)
{
    rebuild = true;
    if (enabled)
        gfx_dirty(left_edge(), origin(), width(), height());
}

void softkeys_close(void)
{
    invalidate();
    mode = DOCK;
    ctrl = shift = caps = false;
    held = pressed = 0;
    invalidate();
}

bool softkeys_held(int key) { return held && held == key; }

static int activate(int raw)
{
    int key = symbol(raw);
    switch (raw) {
    case NAV_KEY:
        mode = NAV;
        break;
    case ABC:
        mode = TYPE;
        break;
    case MOVE:
        bottom = !bottom;
        break;
    case HIDE:
        softkeys_close();
        break;
    case SHIFT:
        shift = !shift;
        break;
    case CAPS:
        caps = !caps;
        break;
    case CTRL:
        ctrl = !ctrl;
        break;
    case GO:
        softkeys_close();
        return context & IN_KEEP_QUIT_CHORD ? CHORD('q') : context & IN_STREAM ? K_ENTER : CHORD(' ');
    default:
        if (ctrl && key == K_ENTER)
            key = K_OK;
        else if (ctrl && key >= 32 && key < 127)
            key = CHORD(key);
        shift = ctrl = false;
        if (key == K_ESC)
            softkeys_close();
        return key;
    }
    return K_NONE;
}

/* Once a finger belongs to a button, keep it until lift even when the
 * panel moves or collapses. Never leak a release into a map tap or game. */
bool softkeys_poll(hal_touch_t t, int flags, uint32_t now, int *key)
{
    static bool recovering;
    static uint32_t since;
    bool show = cfg.touch_on && (cfg.touch_keys == 1 || (!cfg.touch_keys && !hal_kbd_connected()));
    int new_context = flags & (IN_KEEP_QUIT_CHORD | IN_STREAM);
    int old_pressed = pressed, old_mode = mode;
    bool old_bottom = bottom, old_ctrl = ctrl, old_shift = shift, old_caps = caps;
    bool changed = show != enabled || context != new_context;
    if (changed) {
        invalidate();
        enabled = show;
        context = new_context;
        if (!enabled)
            softkeys_close();
    }
    if (!t.count) {
        if (pressed)
            changed = true;
        outside = captured = recovering = false;
        held = pressed = 0;
    } else if (!enabled) {
        /* Recover from Off with a two-finger hold, including in a script. */
        if (cfg.touch_on && t.count >= 2 && t.y < STEP && t.y2 < STEP) {
            if (!recovering) {
                since = now;
                recovering = true;
            }
            captured = true;
            if (now - since >= 1200) {
                cfg.touch_keys = 1;
                cfg_save();
                changed = enabled = true;
            }
        } else
            recovering = false;
    } else if (captured) {
        if ((held == K_BKSP || (held >= K_UP && held <= K_RIGHT)) && (int32_t)(now - repeat) >= 0) {
            *key = held;
            repeat = now + 80;
        }
    } else if (!outside) {
        int x = t.x - left_edge(), y = t.y - origin();
        if (x >= 0 && x < width() && y >= 0 && y < height()) {
            captured = true;
            int raw = key_at(y / STEP, x * columns() / width());
            held = *key = activate(raw);
            pressed = raw;
            repeat = now + 400;
            changed = true;
        } else
            outside = true;
    }
    if (changed) {
        if (mode != old_mode || bottom != old_bottom) {
            int w = old_mode == DOCK ? DOCK_W : LCD_W;
            int h = old_mode == TYPE ? MAX_ROWS * STEP : STEP;
            gfx_dirty((LCD_W - w) / 2, old_bottom ? LCD_H - h : 0, w, h);
            invalidate();
        } else if (rebuild || old_ctrl != ctrl || old_shift != shift || old_caps != caps) {
            invalidate();
        } else if (enabled) {
            repaint[0] = old_pressed;
            repaint[1] = pressed;
        }
        /* Commands return to the app immediately. Its next flush combines
         * key feedback with the new content in one pass. */
        if (!*key)
            gfx_flush();
    }
    return captured;
}

void softkeys_prepare(void)
{
    static int font_width;
    static theme_t theme;
    if (!enabled)
        return;
    if (font_width != FW || memcmp(&theme, &T, sizeof T)) {
        theme = T;
        font_width = FW;
        invalidate();
    }
    if (!rebuild && !repaint[0] && !repaint[1])
        return;
    int x0 = left_edge(), w = width(), h = height();
    /* The UI task is the sole owner of gfx_fb. Reuse its glyph rasterizer
     * with the same stride, in local layer coordinates. */
    uint16_t *app = gfx_fb;
    gfx_fb = layer;
    softkeys_drawing = true;
    if (rebuild)
        gfx_fill(x0, 0, w, h, T.bg);
    int n = columns();
    for (int row = 0; row < h / STEP; row++) {
        for (int i = 0; i < n;) {
            int k = key_at(row, i), start = i++;
            while (i < n && key_at(row, i) == k)
                i++;
            if (!rebuild && k != repaint[0] && k != repaint[1])
                continue;
            int x = x0 + start * w / n, y = row * STEP, cell = i * w / n - start * w / n;
            if (!rebuild) {
                softkeys_drawing = false;
                gfx_dirty(x, origin() + y, cell, STEP);
                softkeys_drawing = true;
            }
            bool on = k == pressed || (k == SHIFT && shift) || (k == CTRL && ctrl) || (k == CAPS && caps);
            char tmp[2];
            const char *s = label(k, tmp);
            color_t bg = on ? T.hi : (k == K_ESC || k == K_ENTER || k == HIDE) ? T.fg : T.bg;
            color_t fg = bg != T.bg ? T.bg : k >= 128 ? T.hi : T.fg;
            gfx_fill(x + 2, y + 2, cell - 4, STEP - 4, bg);
            gfx_rect(x + 2, y + 2, cell - 4, STEP - 4, on ? T.hi : T.dim);
            gfx_text(x + (cell - (int)strlen(s) * FW) / 2, y + (STEP - FH) / 2, s, fg, bg);
        }
    }
    gfx_fb = app;
    softkeys_drawing = false;
    rebuild = false;
    repaint[0] = repaint[1] = 0;
}

/* Return the composed scanline. Only the small dock can share a row
 * with the app, and only the requested span needs valid pixels. */
const uint16_t *softkeys_row(int y, int first, int last, const uint16_t *app)
{
    static uint16_t composite[LCD_W];
    if (!enabled || y < origin() || y >= origin() + height())
        return app;
    int x = left_edge(), end = x + width();
    if (last < x || first >= end)
        return app;
    const uint16_t *keys = layer + LCD_W * (y - origin());
    if (first >= x && last < end)
        return keys;
    memcpy(composite + first, app + first, (last - first + 1) * sizeof *app);
    memcpy(composite + x, keys + x, width() * sizeof *keys);
    return composite;
}
