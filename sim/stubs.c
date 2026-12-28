/* Weak placeholders so the simulator links while a module is missing or
 * excluded (make EXCLUDE="flavours/tdeck/app/files/files.c ..."). Real modules override them. */
#include "core/bd.h"
#define STUB(name) __attribute__((weak)) void name(void) { ui_msg("STUB", #name " is not built in"); }
STUB(app_files) STUB(app_editor) STUB(app_notes) STUB(app_chess) STUB(app_games)
STUB(app_apps) STUB(app_settings) STUB(app_keys)
__attribute__((weak)) void edit_file(const char *p)  { ui_msg("STUB", "edit_file %s", p ? p : "-"); }
__attribute__((weak)) void view_image(const char *p) { ui_msg("STUB", "view_image %s", p); }
__attribute__((weak)) void view_video(const char *p) { ui_msg("STUB", "view_video %s", p); }
__attribute__((weak)) void script_run(const char *p) { ui_msg("STUB", "script_run %s", p); }

/* mesh protocol placeholders (when commons/mesh/meshtastic or meshcore is excluded): the UI still runs */
#include "mesh/mesh.h"
static bool st_radio(hal_lora_cfg_t *c) { c->freq_hz = 869525000u; c->bw_hz = 250000; c->sf = 11; c->cr = 5; c->sync = 0x2B; c->preamble = 16; c->power_dbm = 20; return true; }
static void st_void(void) {}
static void st_rx(const uint8_t *p, int n, int r, int s) {}
static void st_tick(uint32_t now) {}
static uint32_t st_send(uint32_t to, int chan, const char *t) { static uint32_t id = 100; return ++id; }
static int st_nchan(void) { return 1; }
static const char *st_chan(int i) { return "LongFast"; }
static bool st_dm(const mesh_node_t *n) { return n->has_key; }
__attribute__((weak)) const mesh_proto_t mesh_mt = { "Meshtastic", st_radio, st_void, st_rx, st_tick, st_send, st_void, st_nchan, st_chan, st_dm };
__attribute__((weak)) const mesh_proto_t mesh_mc = { "MeshCore", st_radio, st_void, st_rx, st_tick, st_send, st_void, st_nchan, st_chan, st_dm };
__attribute__((weak)) int mt_preset_count(void) { return 1; }
__attribute__((weak)) const char *mt_preset_name(int i) { return "LongFast"; }
__attribute__((weak)) int mc_preset_count(void) { return 1; }
__attribute__((weak)) const char *mc_preset_name(int i) { return "EU 869.525"; }
__attribute__((weak)) void mc_preset_apply(int i) {}
__attribute__((weak)) uint32_t mc_ts_get(void) { return 0; }
__attribute__((weak)) void mc_ts_set(uint32_t t) {}
