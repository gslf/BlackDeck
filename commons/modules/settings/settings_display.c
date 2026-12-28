/* BlackDeck - SETUP: the Display, Keyboard & input and Sound pages.
 *
 * Three plain tables over fields of cfg; the page runner applies the changes
 * through cfg_apply(), the callbacks here only add what that does not cover
 * (a full repaint, a confirmation beep). */
#include "modules/ui.h"
#include "modules/settings/settings_i.h"

static const char *const theme_names[N_THEMES] = { "DECK", "AMBER", "GREEN", "ICE", "MONO", "PAPER" };
/* Choices for cfg.idle_idx; the durations themselves are in idle_seconds() (core). */
const char *const settings_idle_names[SETTINGS_N_IDLE] = {
    "never", "15 s", "30 s", "1 min", "2 min", "5 min", "10 min"
};

/* ------------------------------------------------------------------ display */

/* A panel setting (rotation, inversion, colour order) changed: repaint everything. */
static void lcd_changed(void)
{
    gfx_invalidate();
}

/* SETUP > Display: brightness, theme, font, screen timeout and panel quirks. */
void settings_page_display(void)
{
    const settings_item_t it[] = {
        { "Brightness", IT_RANGE, &cfg.brightness, 1, 16 },
        { "Theme", IT_CHOICE, &cfg.theme, 0, N_THEMES, theme_names },
        { "Font", IT_CHOICE, &cfg.font, 0, 2, font_names },
        { "Screen off after", IT_CHOICE, &cfg.idle_idx, 0, SETTINGS_N_IDLE, settings_idle_names },
        { "Rotate 180\xC2\xB0", IT_TOGGLE, &cfg.rot180, 0, 1, NULL, lcd_changed },
        { "Invert colours", IT_TOGGLE, &cfg.invert, 0, 1, NULL, lcd_changed },
        { "Swap red/blue", IT_TOGGLE, &cfg.bgr, 0, 1, NULL, lcd_changed },
    };

    settings_page_run("SETUP \xE2\x80\xA2 DISPLAY", it, ARRAY_N(it), -1);
}

/* -------------------------------------------------------------------- input */

/* Info row: which keyboard firmware / mode the HAL detected. */
static void kbd_mode_info(char *buf, int n)
{
    snprintf(buf, n, "%s", hal_kbd_mode());
}

/* SETUP > Keyboard & input: key backlight, trackball sensitivity, touch, key click. */
#if BD_TOUCH_KEYS
static const char *const key_modes[] = {"Auto", "On", "Off"};
static void key_mode_changed(void)
{
    if (cfg.touch_keys == 2)
        ui_toast("Hold two fingers at the top to restore keys");
}

static void check_touch(void)
{
    if (!hal_kbd_connected() && !cfg.touch_on) {
        cfg.touch_on = 1;
        hal_touch_set(true);
        ui_toast("Attach the keyboard to disable touch");
    }
}
#endif

void settings_page_input(void)
{
    const settings_item_t it[] = {
        { "Key backlight", IT_RANGE, &cfg.kbd_light, 0, 10 },
        { "Keyboard", IT_INFO, NULL, 0, 0, NULL, NULL, kbd_mode_info },
#if BD_TRACKBALL
        { "Trackball steps per move", IT_RANGE, &cfg.ball_sens, 1, 5 },
#endif
#if BD_TOUCH_KEYS
        { "Touch screen", IT_TOGGLE, &cfg.touch_on, 0, 1, NULL, check_touch },
        { "On-screen keys", IT_CHOICE, &cfg.touch_keys, 0, 3, key_modes, key_mode_changed },
#else
        { "Touch screen", IT_TOGGLE, &cfg.touch_on, 0, 1 },
#endif
        { "Key click", IT_TOGGLE, &cfg.key_click, 0, 1 },
    };

    settings_page_run("SETUP \xE2\x80\xA2 KEYBOARD & INPUT", it, ARRAY_N(it), BD_TOUCH_KEYS ? 300 : -1);
}

/* -------------------------------------------------------------------- sound */

/* Action: play two rising notes (880 Hz then 1320 Hz) at the current volume. */
static void test_tone(void)
{
    hal_tone(880, 120, cfg.volume);
    hal_sleep(140);
    hal_tone(1320, 160, cfg.volume);
}

/* The volume changed: a short beep lets the user hear the new level. */
static void vol_changed(void)
{
    hal_tone(1320, 60, cfg.volume);
}

/* SETUP > Sound: volume, key click and a test tone. */
void settings_page_sound(void)
{
    const settings_item_t it[] = {
        { "Volume", IT_RANGE, &cfg.volume, 0, 10, NULL, vol_changed },
        { "Key click", IT_TOGGLE, &cfg.key_click, 0, 1 },
        { "Test tone", IT_ACTION, NULL, 0, 0, NULL, test_tone },
    };

    settings_page_run("SETUP \xE2\x80\xA2 SOUND", it, ARRAY_N(it), -1);
}
