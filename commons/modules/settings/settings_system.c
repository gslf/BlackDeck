/* BlackDeck - SETUP: the Date & time, Power and Storage pages (the Storage page also holds
 * the USB drive settings; the drive itself is core/usb.c). */
#include <sys/time.h>
#include <time.h>
#include "modules/settings/settings_i.h"
#include "core/usb.h"

#define YEAR_MIN 2024                        /* a clock before this year counts as "not set" */
#define YEAR_MAX 2099
#define TZ_MENU_MAX 24                       /* time zones offered in the menu */

#if BD_CPU_CONTROL
static const char *const cpu_names[] = { "80 MHz", "160 MHz", "240 MHz" };     /* choices for cfg.cpu_idx */
#endif
#if BD_USB_DRIVE
/* choices for cfg.usb_mode, in USB_* order */
static const char *const usb_mode_names[N_USB_MODES] = { "ask", "share SD", "serial only" };
#endif

/* --------------------------------------------------------------------- time */

/* Info row: local date and time, or "not set" while the clock was never set. */
static void now_info(char *buf, int n)
{
    time_t t = time(NULL);
    struct tm tm;

    localtime_r(&t, &tm);
    if (tm.tm_year + 1900 < YEAR_MIN) {
        snprintf(buf, n, "not set");
    } else {
        snprintf(buf, n, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
}

/* Info row: name of the selected time zone. */
static void tz_info(char *buf, int n)
{
    snprintf(buf, n, "%s", tzs[cfg.tz_idx].name);
}

/* Action: choose the time zone from a menu and apply it at once. */
static void tz_pick(void)
{
    const char *items[TZ_MENU_MAX];
    int n = MIN(n_tz, TZ_MENU_MAX);
    int r;

    for (int i = 0; i < n; i++)
        items[i] = tzs[i].name;
    r = ui_menu("TIME ZONE", items, n, cfg.tz_idx);
    if (r >= 0) {
        cfg.tz_idx = (uint8_t)r;
        settings_mark_changed();
        cfg_apply();
    }
}

/* Action: type the local date and time ("yyyy-mm-dd hh:mm", pre-filled with
 * the current one) and set the system clock, seconds at zero. */
static void time_set(void)
{
    char buf[24];
    int y, mo, d, h, mi;
    struct tm tm;
    struct timeval tv;

    now_info(buf, sizeof buf);
    if (!strcmp(buf, "not set"))
        strcpy(buf, "2026-01-01 12:00");
    else
        buf[16] = 0;                         /* cut the seconds off "yyyy-mm-dd hh:mm:ss" */
    if (!ui_input("DATE TIME  yyyy-mm-dd hh:mm", buf, sizeof buf))
        return;
    if (sscanf(buf, "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) != 5 || y < YEAR_MIN || y > YEAR_MAX ||
        mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59) {
        ui_toast("invalid date");
        return;
    }
    tm = (struct tm){
        .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_isdst = -1
    };
    tv = (struct timeval){ .tv_sec = mktime(&tm) };
    if (tv.tv_sec == (time_t)-1) {
        ui_toast("invalid date");
        return;
    }
    settimeofday(&tv, NULL);
    ui_toast("clock set");
}

/* Action: ask the time server now (needs a WiFi connection). */
static void ntp_now(void)
{
    if (hal_wifi_state() != WIFI_CONNECTED) {
        ui_msg("TIME", "Connect to WiFi first.");
        return;
    }
    hal_ntp_start();
    ui_toast("asking the time server...");
}

/* SETUP > Date & time. Redrawn every second so the clock ticks. */
void settings_page_time(void)
{
    const settings_item_t it[] = {
        { "Now", IT_INFO, NULL, 0, 0, NULL, NULL, now_info },
        { "Zone", IT_INFO, NULL, 0, 0, NULL, NULL, tz_info },
        { "Choose time zone", IT_ACTION, NULL, 0, 0, NULL, tz_pick },
        { "Set date and time by hand", IT_ACTION, NULL, 0, 0, NULL, time_set },
        { "Set clock from internet (NTP)", IT_TOGGLE, &cfg.ntp_on, 0, 1 },
        { "Sync with NTP now", IT_ACTION, NULL, 0, 0, NULL, ntp_now },
    };

    settings_page_run("SETUP \xE2\x80\xA2 DATE & TIME", it, ARRAY_N(it), 1000);
}

/* -------------------------------------------------------------------- power */

/* Info row: battery charge, voltage and whether it is charging. */
static void batt_info(char *buf, int n)
{
    int mv = hal_batt_mv();
    int pct = sys_batt_pct();

    if (mv <= 0 || pct < 0)
        snprintf(buf, n, "no reading");
    else
        snprintf(buf, n, "%d%%  %d.%02d V%s", pct, mv / 1000, mv % 1000 / 10,
                 sys_charging() ? "  charging" : "");
}

/* Action: turn the screen off now (the same as the global shortcut). */
static void do_sleep(void)
{
    sys_action(ACT_SCREENOFF);
}

/* Action: after confirmation, save the settings and reboot. */
static void do_restart(void)
{
    if (ui_confirm("Restart the device?")) {
        cfg_save();
        hal_restart();
    }
}

/* SETUP > Power. Redrawn every two seconds to follow the battery. */
void settings_page_power(void)
{
    const settings_item_t it[] = {
        { "Battery", IT_INFO, NULL, 0, 0, NULL, NULL, batt_info },
#if BD_CPU_CONTROL
        { "CPU speed", IT_CHOICE, &cfg.cpu_idx, 0, 3, cpu_names },
#endif
        { "Screen off after", IT_CHOICE, &cfg.idle_idx, 0, SETTINGS_N_IDLE, settings_idle_names },
        { "Screen off now", IT_ACTION, NULL, 0, 0, NULL, do_sleep },
        { "Restart", IT_ACTION, NULL, 0, 0, NULL, do_restart },
    };

    settings_page_run("SETUP \xE2\x80\xA2 POWER", it, ARRAY_N(it), 2000);
}

/* ------------------------------------------------------------------ storage */

/* Write the size and free space of the filesystem mounted at `mount` ("/sd",
 * "/int"): in GB with one decimal from 1 GB up, otherwise in MB. */
static void usage(const char *mount, char *buf, int n)
{
    uint64_t total, avail;                   /* bytes */

    if (!hal_fs_usage(mount, &total, &avail)) {
        snprintf(buf, n, "not mounted");
        return;
    }
    if (total >= (1ull << 30)) {
        /* whole GB, then tenths taken from the remainder below 1 GB */
        snprintf(buf, n, "%u.%u GB, %u.%u GB free", (unsigned)(total >> 30),
                 (unsigned)((total & 0x3FFFFFFF) * 10 >> 30), (unsigned)(avail >> 30),
                 (unsigned)((avail & 0x3FFFFFFF) * 10 >> 30));
    } else {
        snprintf(buf, n, "%u MB, %u.%u MB free", (unsigned)(total >> 20), (unsigned)(avail >> 20),
                 (unsigned)((avail & 0xFFFFF) * 10 >> 20));
    }
}

/* Info row: SD card usage. */
static void sd_info(char *buf, int n)
{
    usage("/sd", buf, n);
}

/* Info row: internal flash usage. */
static void int_info(char *buf, int n)
{
    usage("/int", buf, n);
}

/* Action: try to mount the SD card again (after inserting one). */
static void sd_remount(void)
{
    ui_busy("mounting SD...");
    ui_toast(hal_sd_mount() ? "SD card mounted" : "no SD card found");
}

/* Info row: whether a computer is on the USB port (a plain charger cannot be told from no cable). */
static void usb_info(char *buf, int n)
{
    snprintf(buf, n, "%s", hal_usb_power() ? "connected" : "not connected");
}

#if BD_USB_DRIVE
/* Action: share the SD card with the computer as a USB drive now. SETUP is closed first;
 * the page runner unwinds because an app switch is then pending. */
static void usb_share(void)
{
    if (!hal_usb_power() &&
        !ui_confirm("No computer is connected. Share the SD card anyway and wait for one?"))
        return;
    usb_share_request();
}

#endif

/* SETUP > Storage. Redrawn every second to follow the card and the USB cable. */
void settings_page_storage(void)
{
    const settings_item_t it[] = {
        { "SD card", IT_INFO, NULL, 0, 0, NULL, NULL, sd_info },
        { "Internal", IT_INFO, NULL, 0, 0, NULL, NULL, int_info },
        { "Computer", IT_INFO, NULL, 0, 0, NULL, NULL, usb_info },
        { "Mount SD card again", IT_ACTION, NULL, 0, 0, NULL, sd_remount },
#if BD_USB_DRIVE
        { "When connected to a PC", IT_CHOICE, &cfg.usb_mode, 0, N_USB_MODES, usb_mode_names },
        { "Share SD card over USB now", IT_ACTION, NULL, 0, 0, NULL, usb_share },
#endif
    };

    settings_page_run("SETUP \xE2\x80\xA2 STORAGE", it, ARRAY_N(it), 1000);
}
