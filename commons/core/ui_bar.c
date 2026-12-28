/* BlackDeck - UI: the two bars that frame every app screen.
 *
 * Row 0 is the status bar: app title on the left; on the right the firmware
 * version, the indicators
 * (keyboard modifier, mesh, WiFi, Bluetooth, GPS), the battery and the clock.
 * The last row shows the app's key hints, or a toast for a moment.
 *
 * ui_frame() draws both and remembers their text; ui_tick(), called by the
 * housekeeping while an app waits for input, redraws them when something
 * changes. The pop-up widgets are in ui_list.c and ui_dialog.c. */
#include <stdarg.h>
#include <time.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "core/sys_i.h"
#include "mesh/mesh.h"

#define TOAST_MS        1500                 /* how long a toast stays up */
#define CLOCK_MIN_YEAR  2024                 /* an earlier date means the clock was never set */
#define MESH_UNREAD_MAX 99                   /* largest unread count shown */

static char cur_title[48], cur_hints[96];    /* texts of the two bars, as given to ui_frame() */
static char toast[64];                       /* toast text, shown while toast_until != 0 */
static char last_right[40];                  /* right side of the status bar as last drawn */
static bool bar_on;                          /* false while a full-screen app owns the whole screen */
static uint32_t toast_until;                 /* hal_ms() time the toast expires, 0 = no toast */

/* 5x8 lightning bolt drawn in the status bar while the battery is charging */
#define BOLT_W 5
#define BOLT_H 8
static const uint8_t bolt_bits[BOLT_H] = { 0x18, 0x30, 0x60, 0xF8, 0x30, 0x60, 0xC0, 0x80 };

/* Build the right side of the top bar. *bolt receives the cell (within the
 * string) kept blank for the charging bolt, or -1 when not charging.
 * Layout: v<version> [^ ][M<n> ][W ][B ][G ][bolt]<pct>% hh:mm
 *   ^   keyboard modifier held       M / M<n>  mesh running / n unread messages
 *   W/w WiFi connected / connecting  B/b       Bluetooth with / without a phone connected
 *   G/g GPS with / without a fix */
static void build_right(char *r, size_t n, int *bolt)
{
    char clk[8] = "--:--", bat[16] = "";
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 >= CLOCK_MIN_YEAR)
        snprintf(clk, sizeof clk, "%02d:%02d", tm.tm_hour, tm.tm_min);

    int pct = sys_batt_pct();
    bool chg = sys_charging();
    if (pct >= 0)
        snprintf(bat, sizeof bat, "%s%d%% ", chg ? " " : sys_batt_low() ? "!" : "", pct);
    else if (chg)
        strcpy(bat, "  ");                    /* powered without a battery reading: bolt only */

    int ws = hal_wifi_state(), mu = BD_MESH ? mesh_unread() : 0;
    char mesh[16] = "";
    if (mu)
        snprintf(mesh, sizeof mesh, "M%d ", MIN(mu, MESH_UNREAD_MAX));
    else if (BD_MESH && mesh_proto())
        strcpy(mesh, "M ");

    int pre = snprintf(r, n, "v" BD_VERSION " %s%s%s%s%s",
                       hal_kbd_mod() ? "^ " : "",
                       mesh,
                       ws == WIFI_CONNECTED ? "W " : ws == WIFI_CONNECTING ? "w " : "",
                       !cfg.bt_on ? "" : hal_bt_peer(NULL, 0, NULL) ? "B " : "b ",
                       cfg.gps_on ? (gps.fix ? "G " : "g ") : "");
    if (bolt)
        *bolt = chg ? pre : -1;
    snprintf(r + pre, n - pre, "%s%s ", bat, clk);
}

/* Redraw the status bar: title on the left, indicators right-aligned. */
void ui_status(void)
{
    char left[64], right[40];
    int bolt;
    build_right(right, sizeof right, &bolt);
    bd_strlcpy(last_right, right, sizeof last_right);
    snprintf(left, sizeof left, " %s", cur_title);
    int rl = utf8_len(right);
    tui_textn(0, 0, COLS - rl, left, A_DINV);
    tui_textn(COLS - rl, 0, rl, right, A_DINV);
    if (bolt >= 0) {                          /* charging: bolt in the blank cell before the percentage */
        color_t fg, bg;
        tui_colors(A_DINV, &fg, &bg);
        gfx_bitmap(OX + (COLS - rl + bolt) * FW + (FW - BOLT_W) / 2, (FH - BOLT_H) / 2,
                   BOLT_W, BOLT_H, bolt_bits, 1, fg);
    }
}

/* Redraw the bottom row: the toast if one is up, the key hints otherwise. */
static void draw_hints(void)
{
    if (toast_until)
        tui_textn(0, ROWS - 1, COLS, toast, A_HINV);
    else
        tui_textn(0, ROWS - 1, COLS, cur_hints, A_DIM);
    if (!toast_until && OX) {                 /* clear margins left by an inverse toast */
        gfx_fill(0, (ROWS - 1) * FH, OX, FH, T.bg);
        gfx_fill(OX + COLS * FW, (ROWS - 1) * FH, LCD_W - OX - COLS * FW, FH, T.bg);
    }
}

/* Keep the bars in place when an app only updates the body incrementally. */
void ui_bars(const char *title, const char *hints)
{
    char h[96];
    snprintf(h, sizeof h, " %s", hints ? hints : "");
    if (!bar_on || strcmp(cur_title, title ? title : "")) {
        bd_strlcpy(cur_title, title ? title : "", sizeof cur_title);
        ui_status();
    }
    if (!bar_on || strcmp(cur_hints, h)) {
        bd_strlcpy(cur_hints, h, sizeof cur_hints);
        draw_hints();
    }
    bar_on = true;
}

void ui_frame(const char *title, const char *hints)
{
    gfx_fill(0, FH, LCD_W, LCD_H - 2 * FH, T.bg);
    if (ROWS * FH < LCD_H)
        gfx_fill(0, ROWS * FH, LCD_W, LCD_H - ROWS * FH, T.bg);
    bar_on = false;
    ui_bars(title, hints);
}

/* For apps that draw the whole screen themselves: stop refreshing the bars
 * and drop toasts, until the next ui_frame(). */
void ui_nobar(void)
{
    bar_on = false;
    toast_until = 0;
}

/* Show a printf-style message in the bottom row for TOAST_MS. Ignored while
 * the bars are off. */
void ui_toast(const char *fmt, ...)
{
    char buf[60];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (!bar_on)
        return;
    snprintf(toast, sizeof toast, " %s", buf);
    toast_until = hal_ms() + TOAST_MS;
    if (!toast_until)                         /* 0 means "no toast": avoid it if the timer wraps exactly there */
        toast_until = 1;
    draw_hints();
}

/* Periodic refresh: take down an expired toast and redraw the status bar if
 * its right side (clock, battery, indicators) would now read differently.
 * Returns true if anything was drawn. */
bool ui_tick(void)
{
    bool drew = false;
    if (!bar_on)
        return false;
    if (toast_until && (int32_t)(hal_ms() - toast_until) >= 0) {
        toast_until = 0;
        draw_hints();
        drew = true;
    }
    char right[40];
    build_right(right, sizeof right, NULL);
    if (strcmp(right, last_right)) {
        ui_status();
        drew = true;
    }
    return drew;
}
