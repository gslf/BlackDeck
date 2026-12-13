/* BlackDeck - SETUP app internals.
 *
 * SETUP puts every piece of hardware in one place. Almost every page is just
 * a table of items (toggles, ranges, choices, actions, read-only values) shown
 * and edited by one generic page runner; changes apply live and are saved on
 * leaving the page. The app is split like this:
 *
 *   settings.c          main menu (app_settings), About box, factory reset
 *   settings_page.c     the page runner
 *   settings_display.c  Display, Keyboard & input, Sound
 *   settings_wifi.c     WiFi
 *   settings_radio.c    Bluetooth, GPS
 *   settings_mesh.c     Mesh radio: the page itself (settings_mesh, opened from the MESH app)
 *   settings_mesh_edit.c  the dialogs of the Mesh radio page (names, channels, keys, MQTT server)
 *   settings_system.c   Date & time, Power, Storage
 *   keys.c              the KEYS app (shortcut editor), independent of the rest
 *
 * This header declares what those files share; nothing here is used outside
 * the app. Public entry points: app_settings(), app_keys() (core/bd.h) and
 * settings_mesh() (mesh/mesh.h). */
#ifndef SETTINGS_I_H
#define SETTINGS_I_H

#include "apps/apps.h"
#include "hal/hal.h"
#include "core/sys_i.h"
#include "mesh/mesh.h"

/* Kinds of row on a settings page. */
enum {
    IT_TOGGLE,                               /* on / off; any change key flips it */
    IT_RANGE,                                /* number min..max shown as a bar; left / right change it */
    IT_CHOICE,                               /* one of `max` named choices; left / right / enter cycle */
    IT_ACTION,                               /* enter runs fn */
    IT_INFO                                  /* read-only "label  value" line */
};

/* One row of a settings page. Pages build arrays of these with positional
 * initialisers, in this order; trailing fields left out are NULL / 0. */
typedef struct settings_item {
    const char *label;
    uint8_t type;                            /* IT_* */
    uint8_t *val;                            /* the setting itself (toggle, range, choice); NULL otherwise */
    int min, max;                            /* IT_RANGE: limits (inclusive). IT_CHOICE: max = choice count */
    const char *const *choices;              /* IT_CHOICE: the names, indexed by *val */
    void (*fn)(void);                        /* after a change / the action itself */
    void (*info)(char *buf, int n);          /* IT_INFO text, or value text override */
    bool (*visible)(void);                   /* NULL = always shown; else the row exists only while true */
} settings_item_t;

/* ---- settings_page.c ---- */
void settings_page_run(const char *title, const settings_item_t *all, int n_all, int refresh_ms);
void settings_mark_changed(void);            /* cfg was changed by an action: save it when the page closes */

/* ---- the pages (one settings_page_run() table each, unless noted) ---- */
void settings_page_display(void);            /* settings_display.c */
void settings_page_input(void);
void settings_page_sound(void);
void settings_page_wifi(void);               /* settings_wifi.c */
void settings_page_bt(void);                 /* settings_radio.c */
void settings_page_gps(void);
void settings_page_time(void);               /* settings_system.c */
void settings_page_power(void);
void settings_page_storage(void);

/* "Screen off after" choices, shared by the Display and Power pages (settings_display.c). */
enum { SETTINGS_N_IDLE = 7 };
extern const char *const settings_idle_names[SETTINGS_N_IDLE];

/* ---- Mesh radio page ---- */
bool settings_mesh_is_mt(void);             /* protocol selected on the settings page */
void settings_mesh_touch(void);              /* settings_mesh.c: a mesh setting changed, restart on leaving */
void settings_mesh_name(void);               /* settings_mesh_edit.c: the dialogs behind the action rows */
void settings_mesh_mt_channel(void);
void settings_mesh_mc_preset(void);
void settings_mesh_mc_channel(void);
void settings_mesh_mqtt_server(void);

#endif
