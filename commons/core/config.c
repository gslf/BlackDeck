/* BlackDeck - persistent settings.
 *
 * The settings live in one global struct, cfg (declared in bd.h), which the
 * HAL stores in flash as a raw blob. This file loads it, falls back to the
 * defaults when the blob is missing or from another layout, clamps every field
 * to its legal range, and pushes the values to the hardware. */
#include <ctype.h>
#include <time.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "core/sys_i.h"

#define CFG_MAGIC 0xBD01                     /* marks a BlackDeck settings blob */
#define CFG_VER   6                          /* bump whenever the layout of cfg_t changes */

cfg_t cfg;

/* Time zones offered in SETUP. The second string is a POSIX TZ rule:
 * offset from UTC and, where used, when daylight saving time starts and ends. */
const tz_t tzs[] = {
    { "UTC", "UTC0" },
    { "Rome/Paris/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3" },
    { "London/Lisbon", "GMT0BST,M3.5.0/1,M10.5.0" },
    { "Athens/Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4" },
    { "Moscow/Istanbul", "<+03>-3" },
    { "Dubai", "<+04>-4" },
    { "India", "IST-5:30" },
    { "China/Singapore", "CST-8" },
    { "Tokyo/Seoul", "JST-9" },
    { "Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3" },
    { "Sao Paulo", "<-03>3" },
    { "New York", "EST5EDT,M3.2.0,M11.1.0" },
    { "Chicago", "CST6CDT,M3.2.0,M11.1.0" },
    { "Denver", "MST7MDT,M3.2.0,M11.1.0" },
    { "Los Angeles", "PST8PDT,M3.2.0,M11.1.0" },
};
const int n_tz = ARRAY_N(tzs);

/* Reset cfg to the factory settings. Everything not listed here starts at zero. */
static void cfg_defaults(void)
{
    memset(&cfg, 0, sizeof cfg);
    cfg.magic = CFG_MAGIC;
    cfg.ver = CFG_VER;
    cfg.brightness = 12;
    cfg.rot180 = BD_DEFAULT_ROT180;
    cfg.kbd_light = 0;
    cfg.volume = 5;
    cfg.idle_idx = 3;                         /* screen off after 60 s */
    cfg.ball_sens = 2;
    cfg.touch_on = 1;
    cfg.cpu_idx = 2;                          /* 240 MHz */
    cfg.tz_idx = 1;                           /* Rome/Paris/Berlin */
    cfg.ntp_on = 1;
    cfg.chess_level = 4;
    memcpy(cfg.act_key, "hfencgaskmolpudrvw", N_ACT);    /* one letter per ACT_ value, in enum order */
    strcpy(cfg.devname, "BlackDeck");
}

/* Force every field into its legal range, so the rest of the firmware can use
 * the values (often as array indexes) without checking them again. */
static void cfg_sanitize(void)
{
    cfg.brightness = CLAMP(cfg.brightness, 1, 16);
    cfg.kbd_light = MIN(cfg.kbd_light, 10);
    cfg.volume = MIN(cfg.volume, 10);
    cfg.theme %= N_THEMES;
    cfg.touch_keys %= 3;
    cfg.font &= 1;
    cfg.idle_idx = MIN(cfg.idle_idx, n_idle - 1);
    cfg.ball_sens = CLAMP(cfg.ball_sens, 1, 5);
    cfg.cpu_idx = MIN(cfg.cpu_idx, 2);
    cfg.tz_idx = MIN(cfg.tz_idx, n_tz - 1);
    cfg.chess_level = CLAMP(cfg.chess_level, 1, 10);
    cfg.devname[sizeof cfg.devname - 1] = 0;
    for (int i = 0; i < N_WIFI; i++) {
        cfg.wifi_ssid[i][32] = 0;
        cfg.wifi_pass[i][64] = 0;
    }
    for (int i = 0; i < N_ACT; i++) {         /* a shortcut is a lower-case letter, or 0 for none */
        if (!islower((unsigned char)cfg.act_key[i]))
            cfg.act_key[i] = 0;
    }
}

/* Load the settings from flash, or the defaults if there are none that fit this firmware. */
void cfg_load(void)
{
    if (!hal_cfg_load(&cfg, sizeof cfg) || cfg.magic != CFG_MAGIC) {
        cfg_defaults();
    } else if (cfg.ver == 4 || cfg.ver == 5) {
        /* New shortcuts consume the reserved bytes BEFORE act_key.
         * Keep all following settings at their original offsets. */
        int old_count = cfg.ver == 4 ? ACT_VOICE : ACT_CW;
        memmove(cfg.act_key, cfg.act_key + N_ACT - old_count, old_count);
        for (int i = old_count; i < N_ACT; ++i) {
            char letter = "rvw"[i - ACT_VOICE];
            cfg.act_key[i] = memchr(cfg.act_key, letter, i) ? 0 : letter;
        }
        if (cfg.ver == 4 && BD_DEFAULT_ROT180)
            cfg.rot180 = 1;
        cfg.touch_keys = 0;                    /* automatic on first upgrade */
        cfg.ver = CFG_VER;
        cfg_save();
    } else if (cfg.ver != CFG_VER) {
        cfg_defaults();
    }
    cfg_sanitize();
    int actions[N_ACT], count = sys_actions(actions);
    bool enabled[N_ACT] = {false};
    for (int i = 0; i < count; ++i)
        enabled[actions[i]] = true;
    for (int a = 0; a < N_ACT; ++a)
        if (!enabled[a])
            cfg.act_key[a] = 0;
    if (!BD_GPS)
        cfg.gps_on = 0;
}

/* Store the settings in flash. */
void cfg_save(void)
{
    hal_cfg_save(&cfg, sizeof cfg);
}

/* Make the hardware and the drawing code follow the settings: theme, font,
 * panel options, backlights, CPU clock, touch and time zone. */
void cfg_apply(void)
{
    static const int mhz[] = { 80, 160, 240 };            /* CPU clock for each cfg.cpu_idx */
    T = themes[cfg.theme % N_THEMES];
    gfx_set_font(cfg.font);
    hal_lcd_config(cfg.rot180, cfg.invert, cfg.bgr);
    hal_backlight(cfg.brightness);
    hal_kbd_light(cfg.kbd_light * 255 / 10);              /* setting 0..10 -> PWM duty 0..255 */
    hal_cpu_mhz(mhz[cfg.cpu_idx]);
    hal_touch_set(cfg.touch_on);
    setenv("TZ", tzs[cfg.tz_idx].posix, 1);
    tzset();
}
