/* BlackDeck - SETUP: every piece of hardware in one place.
 * Pages are tables of items; changes apply live and are saved on leaving.
 *
 * This file is the main menu of the app, which opens the pages (see
 * settings_i.h for where each one lives), plus the two entries that are not
 * pages: the About box and the factory reset. */
#include "apps/settings/settings_i.h"

/* Main menu entry "About": firmware name and version and the HAL's system report. */
static void page_about(void)
{
    char info[320];

    hal_sysinfo(info, sizeof info);
    ui_msg("ABOUT", BD_LOGO " " BD_NAME " " BD_VERSION "\nultralight TUI firmware for the T-Deck Plus\n\n%s",
           info);
}

/* Main menu entry "Reset settings": after confirmation, wipe the saved
 * configuration and reboot into the defaults. Files and mesh settings stay. */
static void factory_reset(void)
{
    if (!ui_confirm("Reset ALL settings to defaults? Files are not touched."))
        return;
    memset(&cfg, 0, sizeof cfg);             /* an invalid blob makes cfg_load() rebuild defaults */
    cfg_save();
    hal_restart();
}

/* One entry of the main menu. */
typedef struct {
    const char *name;                        /* shown on the left; its first letter is the jump key */
    const char *desc;                        /* short description shown next to it */
    void (*open)(void);                      /* runs the page */
} menu_entry_t;

static const menu_entry_t menu[] = {
    { "Display",          "brightness, theme, font",     settings_page_display },
    { "Keyboard & input", "backlight, trackball, touch", settings_page_input },
    { "Sound",            "volume, key click",           settings_page_sound },
    { "WiFi",             "networks, NTP",               settings_page_wifi },
    { "Bluetooth",        "visibility, scan",            settings_page_bt },
    { "GPS",              "receiver, position",          settings_page_gps },
    { "Mesh radio",       "network, region, keys",       settings_mesh },
    { "Date & time",      "zone, clock",                 settings_page_time },
    { "Power",            "battery, CPU, sleep",         settings_page_power },
    { "Storage",          "SD card, internal flash",     settings_page_storage },
    { "About",            "version, memory",             page_about },
    { "Reset settings",   "factory defaults",            factory_reset },
};

/* The SETUP app: show the main menu until the user goes back.
 * Enter (or a tap) opens the selected page; a letter jumps to the next entry
 * whose name starts with it. */
void app_settings(void)
{
    ui_list_t l = { ARRAY_N(menu), 0, 0 };

    for (;;) {
        int rows = ui_tall_rows(BODY_ROWS);
        int k;

        ui_list_fix(&l, rows);
        ui_frame("SETUP", "enter:open a-z:jump ^q:back");
        tui_tall(BODY_ROW);
        for (int i = 0; i < rows && l.top + i < l.n; i++) {
            int idx = l.top + i;
            bool sel = idx == l.sel;

            tui_textn(0, BODY_ROW + i, COLS, "", sel ? A_INV : A_NORM);
            tui_textn(1, BODY_ROW + i, 18, menu[idx].name, sel ? A_INV : A_HI);
            tui_textn(20, BODY_ROW + i, COLS - 21, menu[idx].desc, sel ? A_INV : A_DIM);
        }
        ui_scrollbar(BODY_ROW, rows, l.n, l.top);
        tui_tall(-1);

        k = in_get(-1);
        if (k == K_QUIT || IS_BACK(k) || k == K_BKSP)
            return;
        if (ui_list_key(&l, k, rows))
            continue;
        if (k == K_TOUCH) {                  /* a tap on a row acts like Enter on it */
            int row = ui_tall_hit(BODY_ROW, in_ty);
            if (row < 0 || row >= rows || l.top + row >= l.n)
                continue;
            l.sel = l.top + row;
            k = K_ENTER;
        }
        if (k == K_ENTER || k == K_OK) {
            menu[l.sel].open();
            if (sys_pending())               /* the page asked for another app: unwind */
                return;
        } else if (k > 0x20 && k < 0x7F) {   /* printable: jump to the next entry starting with that letter */
            for (int i = 1; i <= l.n; i++) {
                int idx = (l.sel + i) % l.n;
                if ((menu[idx].name[0] | 32) == (k | 32)) {    /* | 32: compare ignoring case */
                    l.sel = idx;
                    break;
                }
            }
        }
    }
}
