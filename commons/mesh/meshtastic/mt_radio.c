/* BlackDeck - Meshtastic module: modem presets, band plans and the LoRa settings derived from them.
 *
 * The frequency is not configured directly: the band of the region is cut into channels as wide as
 * the preset's bandwidth and the name of the primary channel picks one of them (RadioInterface.cpp):
 *   numChannels = floor(span / bw); slot = djb2(primary channel name) % numChannels;
 *   freq = start + bw/2 + slot * bw */
#include "mesh/meshtastic/mt_i.h"

#define MT_SYNC_WORD     0x2B                /* RadioLibInterface.h */
#define MT_PREAMBLE      16                  /* symbols */
#define MT_RADIO_MAX_DBM 22                  /* what the SX1262 can do */
#define MT_RADIO_MIN_DBM (-9)

/* MeshRadio.h: preset -> BW/SF/CR. mcfg.mt_preset indexes this table (not the protobuf enum). */
static const mt_preset_t mt_presets[] = {
    { "LongFast",   250000, 11, 5 },
    { "LongSlow",   125000, 12, 8 },
    { "LongMod",    125000, 11, 8 },
    { "LongTurbo",  500000, 11, 8 },
    { "MediumSlow", 250000, 10, 5 },
    { "MediumFast", 250000,  9, 5 },
    { "ShortSlow",  250000,  8, 5 },
    { "ShortFast",  250000,  7, 5 },
    { "ShortTurbo", 500000,  7, 5 },
};

/* config.proto Config.LoRaConfig.ModemPreset of each entry of mt_presets (what the phone app calls them). */
static const uint8_t mt_preset_codes[ARRAY_N(mt_presets)] = {
    0,                                       /* LONG_FAST */
    1,                                       /* LONG_SLOW */
    7,                                       /* LONG_MODERATE */
    9,                                       /* LONG_TURBO */
    3,                                       /* MEDIUM_SLOW */
    4,                                       /* MEDIUM_FAST */
    5,                                       /* SHORT_SLOW */
    6,                                       /* SHORT_FAST */
    8,                                       /* SHORT_TURBO */
};

/* A Meshtastic region: band limits in kHz, the power limit of the firmware in dBm, and its number
 * in config.proto Config.LoRaConfig.RegionCode (for the phone app). */
typedef struct { const char *name; uint32_t lo_khz, hi_khz; int8_t dbm; uint8_t code; } mt_region_t;

/* RadioInterface.cpp RDEF(); matched by name against the core's mesh_regions. */
static const mt_region_t mt_regions[] = {
    { "US",      902000, 928000, 30, 1 },
    { "EU_433",  433000, 434000, 10, 2 },
    { "EU_868",  869400, 869650, 27, 3 },
    { "UK_868",  869400, 869650, 27, 3 },       /* not a firmware region: UK nodes run EU_868 */
    { "CN",      470000, 510000, 19, 4 },
    { "JP",      920500, 923500, 13, 5 },
    { "ANZ",     915000, 928000, 30, 6 },
    { "ANZ_433", 433050, 434790, 14, 22 },
    { "RU",      868700, 869200, 20, 9 },
    { "KR",      920000, 923000, 23, 7 },
    { "TW",      920000, 925000, 27, 8 },
    { "IN",      865000, 867000, 30, 10 },
    { "NZ_865",  864000, 868000, 36, 11 },
    { "TH",      920000, 925000, 27, 12 },
    { "UA_433",  433000, 434700, 10, 14 },
    { "UA_868",  868000, 868600, 14, 15 },
    { "MY_433",  433000, 435000, 20, 16 },
    { "MY_919",  919000, 924000, 27, 17 },
    { "SG_923",  917000, 925000, 20, 18 },
    { "PH_433",  433000, 434700, 10, 19 },
    { "PH_868",  868000, 869400, 14, 20 },
    { "PH_915",  915000, 918000, 24, 21 },
    { "KZ_433",  433075, 434775, 10, 23 },
    { "KZ_863",  863000, 868000, 30, 24 },
    { "NP_865",  865000, 868000, 30, 25 },
    { "BR_902",  902000, 907500, 30, 26 },
};

/* Number of modem presets (for the settings UI). */
int mt_preset_count(void)
{
    return ARRAY_N(mt_presets);
}

/* Display name of preset i, "" if there is no such preset (for the settings UI). */
const char *mt_preset_name(int i)
{
    return i >= 0 && i < ARRAY_N(mt_presets) ? mt_presets[i].name : "";
}

/* The configured preset; an out-of-range setting means the first one (LongFast). */
const mt_preset_t *mt_preset(void)
{
    return &mt_presets[mcfg.mt_preset < ARRAY_N(mt_presets) ? mcfg.mt_preset : 0];
}

/* The configured preset as a ModemPreset number of config.proto. */
uint32_t mt_preset_code(void)
{
    return mt_preset_codes[mt_preset() - mt_presets];
}

/* Index in the preset table (a value for mcfg.mt_preset) of ModemPreset `code`; -1 if we do not have it. */
int mt_preset_by_code(uint32_t code)
{
    for (int i = 0; i < ARRAY_N(mt_presets); i++) {
        if (mt_preset_codes[i] == code)
            return i;
    }
    return -1;
}

/* The band plan of the configured region; NULL for "UNSET" and regions we have no plan for. */
static const mt_region_t *region_plan(void)
{
    if (mcfg.region >= mesh_n_regions || !mesh_regions[mcfg.region].name)
        return NULL;
    for (int i = 0; i < ARRAY_N(mt_regions); i++) {
        if (!strcmp(mt_regions[i].name, mesh_regions[mcfg.region].name))
            return &mt_regions[i];
    }
    return NULL;
}

/* The configured region as a RegionCode number of config.proto; 0 (UNSET) when there is none. */
uint32_t mt_region_code(void)
{
    const mt_region_t *r = region_plan();
    return r ? r->code : 0;
}

/* Index in the core's region list (a value for mcfg.region) of RegionCode `code`; -1 if the core does
 * not offer that region. */
int mt_region_by_code(uint32_t code)
{
    for (int i = 0; i < ARRAY_N(mt_regions); i++) {
        if (mt_regions[i].code != code)
            continue;
        for (int k = 1; k < mesh_n_regions; k++) {
            if (mesh_regions[k].name && !strcmp(mesh_regions[k].name, mt_regions[i].name))
                return k;
        }
    }
    return -1;
}

/* The highest transmit power (dBm) the configured region and the radio allow. */
int mt_region_max_dbm(void)
{
    const mt_region_t *r = region_plan();
    int lim = MIN(MT_RADIO_MAX_DBM, r ? (int)r->dbm : MT_RADIO_MAX_DBM);
    if (mcfg.region < mesh_n_regions && mesh_regions[mcfg.region].max_dbm < lim)
        lim = mesh_regions[mcfg.region].max_dbm;
    return lim;
}

/* Contention slot time of the configured preset: 2.5 symbols + 7.6 ms (28 ms for LongFast). */
uint32_t mt_slot_ms(void)
{
    const mt_preset_t *p = mt_preset();
    uint32_t sym_us = (uint32_t)(((uint64_t)1000000 << p->sf) / p->bw_hz);   /* one symbol = 2^SF / BW */
    return (sym_us * 5 / 2 + 7600) / 1000;
}

/* mesh_proto_t.radio: fill *c with the radio settings for mcfg (region, preset, primary channel).
 * False if there is no region, no band plan for it, or the result would leave the legal band. */
bool mt_radio_cfg(hal_lora_cfg_t *c)
{
    const mt_region_t *r = region_plan();
    if (!c || !r)
        return false;                        /* "UNSET" and anything we have no band plan for */
    const mesh_region_t *core_region = &mesh_regions[mcfg.region];
    const mt_preset_t *p = mt_preset();
    uint32_t span = (r->hi_khz - r->lo_khz) * 1000u;
    if (span < p->bw_hz)
        return false;                        /* the firmware falls back to LongFast here; we refuse */
    uint32_t nch = span / p->bw_hz;
    uint32_t slot = mt_djb2(mt_chan_label(0)) % nch;
    uint32_t f = r->lo_khz * 1000u + p->bw_hz / 2 + slot * p->bw_hz;
    /* the whole channel must lie inside the band the core allows for the region */
    if (core_region->f_hi && (f - p->bw_hz / 2 < core_region->f_lo || f + p->bw_hz / 2 > core_region->f_hi))
        return false;
    int lim = mt_region_max_dbm();
    c->freq_hz = f;
    c->bw_hz = p->bw_hz;
    c->sf = p->sf;
    c->cr = p->cr;
    c->sync = MT_SYNC_WORD;
    c->preamble = MT_PREAMBLE;
    c->power_dbm = (int8_t)CLAMP((int)mcfg.power_dbm, MT_RADIO_MIN_DBM, lim);
    return true;
}
