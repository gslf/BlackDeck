/* BlackDeck - MeshCore module: radio settings.
 *
 * The list of stock radio presets (shown in SETUP > Mesh through mc_preset_*),
 * the default preset of each regulatory region, and the translation of the
 * settings in mcfg into a LoRa configuration for the HAL.
 *
 * Radio (SX1262): sync word 0x12, explicit header, CRC on, normal IQ, preamble
 * 16 symbols for SF >= 9 and 32 symbols for SF <= 8. See the top of mc.c.
 */
#include "mesh/meshcore/mc_i.h"

/* stock presets (title, Hz, Hz, SF, CR, path hash size suggested for that network) */
typedef struct {
    const char *name;
    uint32_t freq_hz, bw_hz;
    uint8_t sf, cr, hash_sz;                 /* cr: coding rate 4/cr; hash_sz: bytes per path hash */
} mc_preset_t;

static const mc_preset_t mc_presets[] = {
    { "EU/UK (Narrow)",          869618000, 62500,  8, 8, 1 },
    { "EU/UK (Deprecated)",      869525000, 250000, 11, 5, 1 },
    { "EU 433MHz (Narrow)",      433650000, 62500,  8, 8, 1 },
    { "EU 433MHz (Long Range)",  433650000, 250000, 11, 5, 1 },
    { "USA",                     910525000, 62500,  7, 5, 1 },
    { "Canada",                  910525000, 62500,  7, 5, 3 },
    { "USA - Southern California", 927875000, 62500, 7, 5, 3 },
    { "Australia",               915800000, 250000, 10, 5, 2 },
    { "Australia (Narrow)",      916575000, 62500,  7, 7, 2 },
    { "Australia (Mid)",         915075000, 125000, 9, 5, 2 },
    { "Australia: SA, WA",       923125000, 62500,  8, 8, 2 },
    { "Australia: QLD",          923125000, 62500,  8, 5, 2 },
    { "New Zealand (Narrow)",    917375000, 62500,  7, 5, 2 },
    { "Czech Republic (Narrow)", 869432000, 62500,  7, 5, 2 },
    { "Netherlands",             869618000, 62500,  7, 5, 1 },
    { "Portugal 868",            869618000, 62500,  7, 6, 1 },
    { "Portugal 433",            433375000, 62500,  9, 6, 1 },
    { "Hungary / Slovakia",      869618000, 62500,  7, 5, 2 },
};
#define MC_NPRESETS ((int)(sizeof mc_presets / sizeof mc_presets[0]))

/* the preset (index in mc_presets) used in a region (name as in mesh_regions) until the user picks one */
static const struct {
    const char *region;
    uint8_t preset;
} mc_region_default[] = {
    { "EU_868", 0 }, { "UK_868", 0 }, { "EU_433", 2 }, { "US", 4 }, { "ANZ", 7 },
};

/* Number of stock presets. */
int mc_preset_count(void)
{
    return MC_NPRESETS;
}

/* Title of preset i, "" when out of range. */
const char *mc_preset_name(int i)
{
    return i >= 0 && i < MC_NPRESETS ? mc_presets[i].name : "";
}

/* Copy the radio settings of preset i into mcfg (not saved, not applied to the radio). */
void mc_preset_apply(int i)
{
    if (i < 0 || i >= MC_NPRESETS)
        return;
    mcfg.mc_freq_hz = mc_presets[i].freq_hz;
    mcfg.mc_bw_hz = mc_presets[i].bw_hz;
    mcfg.mc_sf = mc_presets[i].sf;
    mcfg.mc_cr = mc_presets[i].cr;
}

/* The settings in force: mcfg, or the stock default of the region r when
 * mc_freq_hz == 0. Returns false when there are none (no default for the region). */
static bool mc_params(const mesh_region_t *r, uint32_t *f, uint32_t *bw, uint8_t *sf, uint8_t *cr)
{
    if (mcfg.mc_freq_hz) {
        *f = mcfg.mc_freq_hz;
        *bw = mcfg.mc_bw_hz;
        *sf = mcfg.mc_sf;
        *cr = mcfg.mc_cr;
        return true;
    }
    for (size_t i = 0; i < sizeof mc_region_default / sizeof mc_region_default[0]; i++) {
        if (r->name && !strcmp(r->name, mc_region_default[i].region)) {
            const mc_preset_t *p = &mc_presets[mc_region_default[i].preset];
            *f = p->freq_hz;
            *bw = p->bw_hz;
            *sf = p->sf;
            *cr = p->cr;
            return true;
        }
    }
    return false;
}

/* mesh_proto_t.radio: fill in the LoRa configuration from mcfg. Returns false
 * (never transmit) when no region is set, the modem settings are not ones the
 * radio supports, or the channel does not fit inside the band of the region. */
bool mc_radio(hal_lora_cfg_t *c)
{
    if (!c || mcfg.region == 0 || (int)mcfg.region >= mesh_n_regions)
        return false;
    const mesh_region_t *r = &mesh_regions[mcfg.region];
    uint32_t f, bw;
    uint8_t sf, cr;
    if (!mc_params(r, &f, &bw, &sf, &cr))
        return false;
    if (bw != 62500 && bw != 125000 && bw != 250000 && bw != 500000)
        return false;
    if (sf < 5 || sf > 12 || cr < 5 || cr > 8)
        return false;
    /* the whole channel, not just its centre, must lie inside the band */
    if (f < r->f_lo || f > r->f_hi || f - r->f_lo < bw / 2 || r->f_hi - f < bw / 2)
        return false;
    int p = MIN((int)mcfg.power_dbm, MIN((int)r->max_dbm, MC_RADIO_MAX_DBM));
    memset(c, 0, sizeof *c);
    c->freq_hz = f;
    c->bw_hz = bw;
    c->sf = sf;
    c->cr = cr;
    c->sync = MC_SYNC_WORD;
    c->power_dbm = (int8_t)MAX(p, MC_RADIO_MIN_DBM);
    c->preamble = sf <= 8 ? 32 : 16;         /* symbols, as RadioLibWrapper::preambleLengthForSF */
    return true;
}

/* Path hash size (bytes) to flood with: what the preset in use asks for, else
 * 1 byte (accepted everywhere). When several presets share the same modem
 * settings the first one in the list decides. */
uint8_t mc_radio_hash_size(void)
{
    uint8_t hash_sz = 1;
    uint32_t f, bw;
    uint8_t sf, cr;
    if ((int)mcfg.region < mesh_n_regions && mc_params(&mesh_regions[mcfg.region], &f, &bw, &sf, &cr)) {
        for (int i = MC_NPRESETS - 1; i >= 0; i--) {
            const mc_preset_t *p = &mc_presets[i];
            if (p->freq_hz == f && p->bw_hz == bw && p->sf == sf && p->cr == cr)
                hash_sz = p->hash_sz;
        }
    }
    return hash_sz;
}
