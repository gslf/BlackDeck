/* BlackDeck - internals shared between core files (not for apps).
 *
 * A few modules outside core/ include it too, for the GPS state and the time
 * zone list. */
#ifndef SYS_I_H
#define SYS_I_H
#include "core/bd.h"

/* ---- system.c ---- */
/* Runs the periodic background work (radio, battery, WiFi/NTP, GPS, track log).
 * Called from every wait loop; `ui` says whether the status bar may be redrawn. */
bool sys_tick(bool ui);                      /* housekeeping; true if it drew */

/* The GO menu: every global action with its shortcut letter. */
void sys_quick_menu(void);

/* ---- power.c ---- */
void bt_apply(void);                         /* bt.c: push cfg.bt_on / cfg.phone_link to the Bluetooth radio */
void bt_tick(void);                          /* bt.c: pairing prompts and other Bluetooth housekeeping */
void usb_tick(void);                         /* usb.c: offer / start the USB drive when a computer is connected */
void power_sample(void);                     /* read the battery; updates the gauge and the charging flag */

/* ---- input.c ---- */
/* Screen-off timeout choices: seconds for a cfg.idle_idx value (0 = never)
 * and how many choices there are. */
int  idle_seconds(int idx);
extern const int n_idle;

/* Switch the screen off now and wait for a key or the trackball. */
void in_screen_off(void);

/* ---- ui_bar.c, ui_list.c ---- */
bool ui_tick(void);                          /* status/toast refresh; true if it drew */

/* ui_menu() with hot keys: hot[i] is the key that picks item i at once.
 * NULL gives the plain menu, where a letter jumps to the next item starting with it. */
int  ui_menu_hot(const char *title, const char *const *items, int n, int sel, const char *hot);

/* ---- gps.c ---- */
/* Feed raw bytes from the GPS UART to the NMEA parser. */
void gps_feed(const char *buf, int n);

/* What the GPS last told us. Position, altitude, speed and course keep their
 * last value when the fix is lost. */
typedef struct {
    bool fix, time_ok;                       /* position valid; date and time below valid */
    int sats;                                /* satellites in use */
    double lat, lon;                         /* degrees, north and east positive */
    float alt, speed_kmh, course;            /* metres above sea level, km/h, degrees from north */
    int hh, mm, ss, day, mon, year;          /* UTC */
    uint32_t count;                          /* valid sentences received so far */
} gps_t;
extern gps_t gps;

/* ---- config.c ---- */
/* A time zone choice: display name and POSIX TZ string. cfg.tz_idx indexes tzs[]. */
typedef struct { const char *name, *posix; } tz_t;
extern const tz_t tzs[];
extern const int n_tz;
#endif
