/* BlackDeck - core API.
 *
 * This is the one header every app includes. Everything portable lives behind
 * it; everything that touches hardware lives behind hal/hal.h.
 *
 * The firmware is a single task written in blocking style. An app is a plain
 * function: it draws into the framebuffer, then loops on in_get() and returns
 * when it sees K_QUIT / K_ESC (see IS_BACK). There are no callbacks and no
 * event loop to register with: while an app waits in in_get(), the core flushes
 * the screen, serves the radio, refreshes the status bar, handles the global
 * shortcuts and switches the screen off when idle.
 *
 * Sections, in the order a newcomer usually needs them:
 *   font / charset   8-bit charset and UTF-8 mapping              (text.c, font.c)
 *   color / themes   RGB565 colors and the active theme           (gfx.c)
 *   gfx              pixel framebuffer and drawing primitives     (gfx.c)
 *   text grid        character-cell drawing on top of gfx         (text.c)
 *   input            keys, trackball, touch                       (input.c)
 *   ui               bars, toasts, menus, dialogs, list helpers   (ui_*.c)
 *   fs               files under the virtual paths /sd and /int   (fs.c)
 *   cfg              persistent settings                          (config.c)
 *   sys              app table, global actions, battery, main     (system.c, power.c, ...)
 *   apps             entry points of the built-in apps            (app)
 *   misc             small helpers                                (util.c)
 */
#ifndef BD_H
#define BD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BD_NAME    "BLACKDECK"
#define BD_LOGO    ":#/"                     /* shown before the name in the top bar */
#define BD_VERSION "0.6.2"
#include "profile.h"
#define PATH_MAX_BD 256                      /* longest virtual path, including the NUL */
#define NAME_MAX_BD 96                       /* longest file name, including the NUL */

/* ------------------------------------------------------------------ font */
/* 8-bit charset: 0x20-0x7E ASCII, 0x80-0x9F symbols below, 0xA0-0xFF Latin-1.
 * All text APIs take UTF-8 and map it to this charset. */

/* A fixed-size bitmap font: w x h pixels per glyph, 224 glyphs (codes 0x20..0xFF),
 * h rows per glyph, byte-aligned, most significant bit = leftmost pixel. */
typedef struct { uint8_t w, h; const uint8_t *data; } bd_font_t;
extern const bd_font_t FONT_SMALL, FONT_LARGE;

/* Codes of the symbol glyphs (0x80..0x9F): box drawing, blocks, shades, arrows,
 * triangles and a few marks. Pass them to tui_char() / gfx_char(); in UTF-8
 * strings write the matching Unicode character instead. */
enum {
    CH_HLINE = 0x80, CH_VLINE, CH_TL, CH_TR, CH_BL, CH_BR, CH_LT, CH_RT, CH_TT, CH_BT,
    CH_CROSS, CH_DHLINE, CH_FULL, CH_UPPER, CH_LOWER, CH_LEFT, CH_RIGHT, CH_SHADE1,
    CH_SHADE2, CH_SHADE3, CH_ARL, CH_ARU, CH_ARR, CH_ARD, CH_BULLET, CH_TRI_R, CH_TRI_L,
    CH_TRI_U, CH_TRI_D, CH_SQUARE, CH_ELLIP, CH_CHECK
};

/* Decode one UTF-8 sequence in [p,end) to the 8-bit charset; *adv = bytes used (>=1).
 * Characters the charset does not have come back as '?'; malformed input never
 * makes it read past `end`. */
int utf8_dec(const char *p, const char *end, int *adv);

/* Length of a NUL-terminated UTF-8 string in character cells. */
int utf8_len(const char *s);

/* ----------------------------------------------------------------- color */
typedef uint16_t color_t;                    /* RGB565 */

/* Build a color from 8-bit red, green and blue. */
#define RGB(r, g, b) ((color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

/* A color theme: background, normal text, dimmed text, highlight. */
typedef struct { const char *name; color_t bg, fg, dim, hi; } theme_t;
extern theme_t T;                            /* active theme */
#define N_THEMES 6
extern const theme_t themes[N_THEMES];

/* ------------------------------------------------------------------- gfx */
/* Apps draw into gfx_fb through the functions below; nothing reaches the panel
 * until gfx_flush(), which in_get() calls for you. All coordinates are pixels,
 * (0,0) is the top left corner, and every primitive clips to the screen. */

extern uint16_t *gfx_fb;                     /* LCD_W*LCD_H framebuffer */

/* Text grid geometry for the current font: cell width and height in pixels,
 * number of columns and rows, and the x pixel of column 0 (the grid is centred). */
extern int FW, FH, COLS, ROWS, OX;           /* font cell, grid size, x origin */

/* Allocate the framebuffer. False if there is no memory for it. */
bool gfx_init(void);

/* Select the font and recompute FW/FH/COLS/ROWS/OX. */
void gfx_set_font(int idx);                  /* 0 = 6x12 (53x20), 1 = 8x16 (40x15) */

/* Mark a rectangle as changed. Only needed after writing to gfx_fb directly:
 * the drawing functions below do it themselves. */
void gfx_dirty(int x, int y, int w, int h);

/* Send the changed pixels to the panel. */
void gfx_flush(void);

void gfx_invalidate(void);                  /* force a full resend */

/* Fill the whole screen with one color. */
void gfx_clear(color_t c);

/* Fill a rectangle. */
void gfx_fill(int x, int y, int w, int h, color_t c);

/* Set one pixel. */
void gfx_pixel(int x, int y, color_t c);

/* Draw a one pixel wide line between two points, both included. */
void gfx_line(int x0, int y0, int x1, int y1, color_t c);

void gfx_rect(int x, int y, int w, int h, color_t c);      /* outline */

/* Copy a w x h block of RGB565 pixels (row after row, no padding) to the screen. */
void gfx_blit(int x, int y, int w, int h, const uint16_t *src);

/* 1bpp sprite, MSB first, rows padded to bytes; only set bits are drawn.
 * Each bit becomes a scale x scale square. */
void gfx_bitmap(int x, int y, int w, int h, const uint8_t *bits, int scale, color_t c);

/* Draw one glyph of the current font with its top left corner at (x,y).
 * A glyph that does not fit entirely on the screen is not drawn. */
void gfx_char(int x, int y, int ch, color_t fg, color_t bg);     /* 8-bit code */

/* Draw a UTF-8 string at a pixel position. */
int  gfx_text(int x, int y, const char *utf8, color_t fg, color_t bg);  /* -> end x */

/* Save and restore the whole screen, for pop-ups drawn over an app. */
uint16_t *gfx_save(void);                    /* snapshot (malloc) or NULL */
void gfx_restore(uint16_t *snap);            /* restore + free */

/* ------------------------------------------------------------ text grid */
/* Character-cell drawing: positions are (column, row) in the COLS x ROWS grid
 * and colors come from the active theme through an attribute. Cells outside the
 * grid are silently skipped. */

/* Text attributes: normal, dimmed, highlighted, and the inverse (bar) variants
 * of each: theme background drawn on the fg / hi / dim color. */
enum { A_NORM, A_DIM, A_HI, A_INV, A_HINV, A_DINV };

/* Translate an attribute into the foreground and background colors of the theme. */
void tui_colors(int attr, color_t *fg, color_t *bg);

/* Draw a UTF-8 string, cut at the right edge of the grid. */
void tui_text(int col, int row, const char *utf8, int attr);

/* exactly `width` cells: truncates (with ellipsis) or pads with spaces */
void tui_textn(int col, int row, int width, const char *utf8, int attr);

/* printf into the grid (the formatted text is limited to 159 bytes). */
void tui_printf(int col, int row, int attr, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

/* Draw one character given its 8-bit code (see the CH_ enum). */
void tui_char(int col, int row, int ch, int attr);

/* Fill a w x h block of cells with one character. */
void tui_fill(int col, int row, int w, int h, int ch, int attr);

/* Draw a w x h frame with an empty inside and an optional title in the top edge
 * (NULL or "" for none). `attr` colors the frame; the title is highlighted. */
void tui_box(int col, int row, int w, int h, const char *title, int attr);

/* Tall rows: menus and lists use rows one and a half times as high as the
 * font, easier to tap. tui_tall(r) makes every grid row from r on a tall one
 * (text centred in it); tui_tall(-1) goes back to the plain grid, and must be
 * called before waiting for input. See also ui_tall_rows() / ui_tall_hit(). */
void tui_tall(int first_row);
int  tui_tall_h(void);                       /* pixel height of a tall row */

/* ----------------------------------------------------------------- input */
/* Key codes returned by in_get(). Printable keys are their ASCII code. */
enum {
    K_NONE = 0, K_BKSP = 8, K_TAB = 9, K_ENTER = 13, K_ESC = 27,
    K_UP = 0x100, K_DOWN, K_LEFT, K_RIGHT,
    K_OK,           /* trackball click */
    K_TOUCH,        /* tap: in_tx / in_ty */
    K_QUIT,         /* app must unwind now (global app switch) */
    K_MENU,         /* microphone tap, when requested */
    K_CHORD = 0x200 /* trackball held + key: CHORD('s') */
};

/* Key code of `c` typed while the trackball (or the keyboard's microphone key)
 * is held down. CHORD(' ') and CHORD of the upper-case letters are taken by the
 * global shortcuts inside in_get() and never reach an app. */
#define CHORD(c) (K_CHORD | (c))

extern int in_tx, in_ty;                     /* pixel position of the last K_TOUCH */

/* Flushes the screen, then waits up to timeout_ms (-1 forever, 0 poll).
 * Returns a key code, or K_NONE when the time is up. A long press of the
 * trackball, or of the keyboard's modifier key on its own, arrives as K_ESC. */
int  in_get(int timeout_ms);
/* Allow a standalone mic tap, map gestures, or the VM's unconditional ^q interrupt. */
enum { IN_MIC_MENU = 1, IN_PINCH = 2, IN_KEEP_QUIT_CHORD = 4, IN_HOME = 8, IN_STREAM = 16 };
int  in_get_ex(int timeout_ms, int flags);

void in_activity(void);                      /* keep the screen awake */

/* True while the trackball button is down. */
bool in_ball_held(void);
bool in_key_held(int key);                   /* keyboard or software key */
int  in_pad_contacts(int top, int bottom);     /* three equal-width touch zones, bit mask */

/* The keys that mean "leave this screen": a long press (K_ESC) or the chord
 * modifier + q, which work the same on every screen. */
#define IS_BACK(k) ((k) == K_ESC || (k) == K_QUIT || (k) == CHORD('q'))

/* -------------------------------------------------------------------- ui */
/* Screen layout: row 0 is the status bar (title on the left; indicators,
 * battery and clock on the right), the last row shows key hints or a toast,
 * and the rows in between (BODY_ROW .. BODY_ROW + BODY_ROWS - 1) belong to the app. */

void ui_bars(const char *title, const char *hints);    /* update changed bars only */
void ui_frame(const char *title, const char *hints);   /* bars + clear body */
void ui_status(void);                        /* redraw top bar */
void ui_nobar(void);                         /* full-screen app: no bars, no toasts */

/* Show a short message in the bottom row for a moment (printf style). */
void ui_toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Pop-up menu of n items with `sel` preselected. Returns the index of the item
 * chosen, or -1 if the user backed out. */
int  ui_menu(const char *title, const char *const *items, int n, int sel);

/* Yes/no question (printf style). True only on an explicit yes. */
bool ui_confirm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Message box with word-wrapped, scrollable text (printf style); any key closes it. */
void ui_msg(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* One-line text prompt. `buf` (capacity `size`, NUL included) holds the initial
 * text and receives the result. False if the user cancelled; buf may then have
 * been edited all the same. */
bool ui_input(const char *title, char *buf, int size);

void ui_busy(const char *msg);               /* immediate "please wait" box */

/* State of a scrolling list: number of items, selected item, first visible item. */
typedef struct { int n, sel, top; } ui_list_t;

/* Move the selection with the arrow keys (up/down one item, left/right one
 * page of `rows` items). */
bool ui_list_key(ui_list_t *l, int key, int rows);     /* true if it used the key */

/* Bring sel and top back into range and scroll so the selection is visible. */
void ui_list_fix(ui_list_t *l, int rows);
/* Call after navigation on an unchanged list. -1 requests a complete redraw. */
static inline int ui_list_previous(ui_list_t before, ui_list_t now)
{
    return before.top == now.top && before.n == now.n ? before.sel : -1;
}

/* Draw a scrollbar in the last column, from `row` down `rows` cells, for a list
 * of `total` items whose first visible one is `top`. Nothing is drawn when
 * everything fits. */
void ui_scrollbar(int row, int rows, int total, int top);

/* Lists with tall rows (see tui_tall): how many tall rows fit in the space of
 * `grid_rows` plain rows, and which tall row of a list starting at grid row
 * `first_row` is at pixel y (negative for the plain rows above the list). */
int  ui_tall_rows(int grid_rows);
int  ui_tall_hit(int first_row, int y);

#define BODY_ROW 1                           /* first row an app may draw on */
#define BODY_ROWS (ROWS - 2)                 /* rows between the two bars */

/* -------------------------------------------------------------------- fs */
/* Virtual paths: "/" (mount list), "/sd/...", "/int/..." */

/* One directory entry. */
typedef struct { char name[NAME_MAX_BD]; uint32_t size; bool dir; } fs_ent_t;

/* fopen() on a virtual path. NULL on error. */
FILE *fs_open(const char *vpath, const char *mode);

/* List a directory: directories first, then files, each group by name ignoring case.
 * Returns the number of entries. */
int   fs_list(const char *vpath, fs_ent_t **out);      /* sorted; free(*out); -1 on error */

/* Does the path exist? Fills in *size and *dir when they are not NULL. */
bool  fs_stat(const char *vpath, uint32_t *size, bool *dir);

bool  fs_remove(const char *vpath);                    /* files and (recursively) dirs */
bool  fs_rename(const char *from, const char *to);

/* Create a directory. True also when it exists already. */
bool  fs_mkdir(const char *vpath);

/* Copy one file. A partial copy is deleted on error. */
bool  fs_copy(const char *from, const char *to);

/* Read a whole file of at most `max` bytes; *len (may be NULL) gets its size. */
char *fs_read_all(const char *vpath, size_t *len, size_t max);   /* NUL-terminated, free() */

/* Create or replace a file with `len` bytes of data. */
bool  fs_write_all(const char *vpath, const void *data, size_t len);

/* out = dir + "/" + name, in a buffer of n bytes. */
void  fs_join(char *out, size_t n, const char *dir, const char *name);

/* The result points to a static buffer: use it before the next call. */
const char *fs_ext(const char *name);                  /* lower-case ext without dot, "" if none */

/* The part of a path after the last '/'. */
const char *fs_base(const char *path);

const char *fs_home(void);                             /* "/sd" if mounted else "/int" */

/* ------------------------------------------------------------------- cfg */
#define N_WIFI 4                             /* remembered WiFi networks */

/* Global actions: apps, display controls and screenshots.
 * cfg.act_key is indexed by
 * these values, so their order is part of the stored settings. */
enum { ACT_HOME, ACT_FILES, ACT_EDIT, ACT_NOTES, ACT_CHESS, ACT_GAMES, ACT_APPS,
       ACT_SETUP, ACT_KEYS, ACT_MESH, ACT_MAP, ACT_SCREENOFF, ACT_SHOT, ACT_BRIGHT_UP, ACT_BRIGHT_DN,
       ACT_VOICE, ACT_CAMERA, ACT_CW, N_ACT };

/* The settings. This struct is stored in flash exactly as it is in memory:
 * changing its layout means bumping the version in config.c. */
/* cfg.usb_mode: ask each time, always share the SD card, or leave the port to the serial console */
enum { USB_ASK, USB_DRIVE, USB_SERIAL, N_USB_MODES };
typedef struct {
    uint16_t magic, ver;    /* identify a valid blob of the current layout */
    uint8_t brightness;     /* 1..16 */
    uint8_t kbd_light;      /* 0..10 */
    uint8_t theme, font;    /* index into themes[]; 0 = 6x12, 1 = 8x16 */
    uint8_t volume;         /* 0..10 */
    uint8_t key_click;      /* 1 = short click on every key */
    uint8_t idle_idx;       /* screen-off timeout index */
    uint8_t ball_sens;      /* 1..5 trackball steps per move */
    uint8_t wifi_on, bt_on, gps_on, touch_on;
    uint8_t rot180, invert, bgr;    /* panel orientation and color quirks */
    uint8_t cpu_idx;        /* 0=80 1=160 2=240 MHz */
    uint8_t tz_idx, ntp_on; /* time zone (index into the list in config.c); set the clock from the network */
    uint8_t chess_level, chess_side;
    uint8_t usb_mode;       /* USB_* : what to do when a computer is connected */
    uint8_t phone_link;     /* let the Meshtastic / MeshCore phone app connect over Bluetooth */
    uint8_t touch_keys;     /* Tab5: auto, always or off */
    uint8_t rsv[2];         /* reserved, zero */
    char act_key[N_ACT];    /* global shortcut letters */
    char devname[16];       /* name announced over Bluetooth */
    char wifi_ssid[N_WIFI][33];
    char wifi_pass[N_WIFI][65];
    uint32_t hiscore[8];    /* best scores of the games */
} cfg_t;
extern cfg_t cfg;

/* Read the settings from flash; missing or outdated ones are replaced by the defaults. */
void cfg_load(void);

/* Write the settings to flash. */
void cfg_save(void);

void cfg_apply(void);                        /* push settings to hardware */

/* ------------------------------------------------------------------- sys */
/* A built-in app: launcher name and description, the action that opens it and
 * its entry point. */
typedef struct { const char *name, *desc; int act; void (*run)(void); } app_t;
extern const app_t apps[];
extern const int n_apps;
int sys_actions(int *actions);                /* fills up to N_ACT enabled action IDs */
extern const char *const act_names[N_ACT];   /* display name of each action */

/* Switching apps: sys_goto() only records the request. From then on in_get()
 * returns K_QUIT, so the running app unwinds back to the main loop, which
 * starts the requested one. */
void sys_action(int act);                    /* run a global action (may set pending app) */
bool sys_pending(void);                      /* app switch requested: unwind */
int  sys_take_pending(void);                 /* cancel + return it (-1 none) */

/* Ask for the app behind action `act` to be opened. */
void sys_goto(int act);

int  sys_batt_pct(void);                     /* 0..100, -1 = no reading */
bool sys_batt_low(void);                     /* battery at or below the warning level and not charging */
bool sys_charging(void);                     /* external power detected (power.c) */

/* Play a tone at the volume of the settings (silent when the volume is 0). */
void sys_beep(int hz, int ms);

/* Save the screen as a BMP file under <home>/shots. False on error. */
bool sys_screenshot(void);

/* Switch the screen back on and repaint it after a screen-off. */
void sys_wake(void);

/* Firmware entry point, called once by the platform. Never returns. */
void bd_main(void);

/* ------------------------------------------------------------------ apps */
void app_launcher(void);                     /* home screen */
void app_voice(void);
void app_cw(void);
void app_camera(void);
void voice_play(const char *path);
void app_files(void);
void app_editor(void);                       /* new/untitled document */
void app_notes(void);
void app_chess(void);
void app_games(void);
void app_apps(void);
void app_settings(void);
void app_keys(void);
void app_mesh(void);
void app_map(void);
void edit_file(const char *vpath);           /* NULL = untitled */
void view_image(const char *vpath);
void view_video(const char *vpath);
void script_run(const char *vpath);          /* run an installed .bda app */

/* False when nothing knows how to open that kind of file. */
bool open_path(const char *vpath);           /* dispatch by extension */

/* ------------------------------------------------------------------ misc */
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define ARRAY_N(a) ((int)(sizeof(a) / sizeof((a)[0])))   /* number of elements of an array */

/* Small pseudo-random generator (xorshift32); bd_main() seeds it at boot. */
uint32_t bd_rand(void);
void bd_srand(uint32_t s);

/* Copy at most n-1 bytes and always terminate; returns strlen(s) (as BSD strlcpy). */
size_t bd_strlcpy(char *d, const char *s, size_t n);

#endif
