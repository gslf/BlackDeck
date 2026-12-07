/* BlackDeck - the system: app table, global actions, housekeeping and main loop.
 *
 * bd_main() boots the device and then runs one app after another. Apps never
 * call each other: to switch, somebody calls sys_goto(), which only records
 * the request; in_get() then hands K_QUIT to the running app until it has
 * returned to bd_main(), which starts the requested one.
 *
 * sys_tick() is the background work of this single-task firmware. Every wait
 * loop (in_get(), the screen-off loop) calls it, so the radio, the battery
 * gauge, NTP, the GPS and the track log keep going whatever app is on screen. */
#include <sys/time.h>
#include <time.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "core/sys_i.h"
#include "mesh/mesh.h"
#include "apps/map/map.h"

#define TICK_PERIOD_MS   250                 /* the slow part of sys_tick() runs this often */
#define BATT_PERIOD_MS   5000                /* time between battery readings */
#define BRIGHT_STEP      2                   /* brightness change of one shortcut press */
#define GPS_READS_MAX    4                   /* UART chunks taken per tick */
#define GPS_MIN_YEAR     2024                /* a GPS date before this is not trusted */
#define EPOCH_2024       1704067200          /* 2024-01-01 00:00 UTC: an earlier clock was never set */

static int pending = -1;                     /* action (ACT_...) of the app to open next, -1 = none */

/* Display name of each action, in ACT_ enum order. */
const char *const act_names[N_ACT] = {
    "Home", "Files", "Editor", "Notes", "Chess", "Games", "Apps", "Setup", "Keys", "Mesh", "Map",
    "Screen off", "Screenshot", "Brightness +", "Brightness -"
};

/* The built-in apps, in the order the launcher lists them. */
const app_t apps[] = {
    { "FILES", "browse storage",     ACT_FILES, app_files },
    { "MESH",  "LoRa chat and map",  ACT_MESH,  app_mesh },
    { "MAP",   "offline maps and GPS", ACT_MAP, app_map },
    { "EDIT",  "text editor",        ACT_EDIT,  app_editor },
    { "NOTES", "quick notepad",      ACT_NOTES, app_notes },
    { "CHESS", "play the machine",   ACT_CHESS, app_chess },
    { "GAMES", "retro arcade",       ACT_GAMES, app_games },
    { "APPS",  "installed programs", ACT_APPS,  app_apps },
    { "SETUP", "hardware settings",  ACT_SETUP, app_settings },
    { "KEYS",  "shortcuts",          ACT_KEYS,  app_keys },
};
const int n_apps = ARRAY_N(apps);

/* ------------------------------------------------------------- actions */

/* True when an app switch has been requested and the running app must return. */
bool sys_pending(void)
{
    return pending >= 0;
}

/* Return the requested action and forget it; -1 if there is none. */
int sys_take_pending(void)
{
    int p = pending;
    pending = -1;
    return p;
}

/* Request a switch to the app behind `act` (ACT_HOME or an unknown value: the launcher). */
void sys_goto(int act)
{
    pending = act;
}

/* Play a tone of `hz` Hz for `ms` milliseconds, unless the volume is set to 0. */
void sys_beep(int hz, int ms)
{
    if (cfg.volume)
        hal_tone(hz, ms, cfg.volume);
}

/* Carry out a global action: the immediate ones are done here, the others
 * become a request to switch app. */
void sys_action(int act)
{
    switch (act) {
    case ACT_SCREENOFF:
        in_screen_off();
        break;
    case ACT_SHOT:
        if (sys_screenshot()) {
            sys_beep(1800, 30);
            ui_toast("screenshot saved in %s/shots", fs_home());
        } else {
            ui_toast("screenshot failed");
        }
        break;
    case ACT_BRIGHT_UP:
    case ACT_BRIGHT_DN:
        cfg.brightness = CLAMP((int)cfg.brightness + (act == ACT_BRIGHT_UP ? BRIGHT_STEP : -BRIGHT_STEP), 1, 16);
        hal_backlight(cfg.brightness);
        cfg_save();
        break;
    default:
        if (act >= 0 && act < N_ACT)
            sys_goto(act);
    }
}

/* The GO menu (trackball + space): lists every action with its shortcut
 * letter; the letter also picks the entry directly. */
void sys_quick_menu(void)
{
    static char lines[N_ACT][24];
    const char *items[N_ACT];
    char hot[N_ACT + 1];
    for (int i = 0; i < N_ACT; i++) {
        snprintf(lines[i], sizeof lines[i], "%c  %s", cfg.act_key[i] ? cfg.act_key[i] : ' ', act_names[i]);
        items[i] = lines[i];
        hot[i] = cfg.act_key[i] ? cfg.act_key[i] : '\x01';    /* \x01: a placeholder no key can match */
    }
    hot[N_ACT] = 0;
    int r = ui_menu_hot("GO", items, N_ACT, 0, hot);
    if (r >= 0)
        sys_action(r);
}

/* -------------------------------------------------------- housekeeping */

/* Set the system clock from the UTC date and time of the GPS. */
static void time_from_gps(void)
{
    /* days from civil (Howard Hinnant) -> UTC epoch */
    int y = gps.year, m = gps.mon, d = gps.day;
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + (long)doe - 719468;
    struct timeval tv = { .tv_sec = (time_t)days * 86400 + gps.hh * 3600 + gps.mm * 60 + gps.ss };
    settimeofday(&tv, NULL);
}

/* Background work, called from every wait loop. The radio is served on each
 * call; the rest runs every TICK_PERIOD_MS. With `ui` set the status bar and
 * the toast are refreshed too, and the result says whether anything was drawn
 * (the caller then flushes the screen). */
bool sys_tick(bool ui)
{
    static uint32_t t_fast, t_batt;           /* when the slow part / the battery reading last ran */
    static bool was_conn, gps_time_set;
    uint32_t now = hal_ms();
    mesh_poll();                              /* radio traffic is served on every pass */
    if (now - t_fast < TICK_PERIOD_MS)
        return false;
    t_fast = now;

    if (!t_batt || now - t_batt > BATT_PERIOD_MS) {
        t_batt = now ? now : 1;               /* 0 means "never read" */
        power_sample();
    }

    bool conn = hal_wifi_state() == WIFI_CONNECTED;
    if (conn && !was_conn && cfg.ntp_on)      /* WiFi just came up: ask the network for the time */
        hal_ntp_start();
    was_conn = conn;

    if (cfg.gps_on) {
        char buf[256];
        int n;
        for (int i = 0; i < GPS_READS_MAX && (n = hal_gps_read(buf, sizeof buf)) > 0; i++)
            gps_feed(buf, n);
        /* once per boot, and only if nothing else has set the clock yet */
        if (gps.time_ok && !gps_time_set && gps.year >= GPS_MIN_YEAR && time(NULL) < EPOCH_2024) {
            time_from_gps();
            gps_time_set = true;
        }
    }
    map_track_tick();
    if (ui) {                                 /* these may open dialogs: only where the UI may be drawn */
        bt_tick();
        usb_tick();
    }
    return ui ? ui_tick() : false;
}

/* ------------------------------------------------------------------ main */

/* Boot: bring up the hardware, settings, screen, radios and storage; then run
 * apps forever, the launcher whenever no other app has been requested. */
void bd_main(void)
{
    hal_setup();
    cfg_load();
    if (!gfx_init()) {                        /* no framebuffer: nothing can be shown, halt */
        for (;;)
            hal_sleep(1000);
    }
    cfg_apply();
    mesh_init();
    hal_gps_set(cfg.gps_on);
    if (cfg.wifi_on && hal_wifi_set(true) && cfg.wifi_ssid[0][0])
        hal_wifi_join(cfg.wifi_ssid[0], cfg.wifi_pass[0]);
    bt_apply();
    fs_mkdir("/int/notes");
    fs_mkdir("/int/apps");
    /* seed from whatever differs between boots: uptime, battery noise, clock */
    bd_srand(hal_ms() * 2654435761u ^ (uint32_t)hal_batt_mv() ^ (uint32_t)time(NULL));
    in_activity();

    for (;;) {
        int a = sys_take_pending();
        const app_t *app = NULL;
        for (int i = 0; i < n_apps; i++) {
            if (apps[i].act == a)
                app = &apps[i];
        }
        if (app)
            app->run();
        else
            app_launcher();
    }
}
