/* BlackDeck - mesh core: region table, persistent settings and identity.
 *
 * The settings (mcfg) are stored as one raw mesh_cfg_t in /int/mesh/mesh.cfg,
 * guarded by a magic number that changes whenever the layout does. The identity
 * of the device on both networks is derived from the random seed kept in the
 * settings, so it survives reboots and is the same until the file is deleted. */
#include <time.h>
#include "mesh/mesh_i.h"
#include "mesh/crypto/crypto.h"
#include "core/sys_i.h"

/* Marks a mesh.cfg written with the current mesh_cfg_t layout: "MSH3". */
#define CFG_MAGIC 0x4D534833u

/* File that holds the settings. */
#define CFG_FILE MESH_DIR "/mesh.cfg"

/* Limits enforced on the settings. */
enum {
    POWER_MIN_DBM = 0,
    POWER_MAX_DBM = 22,                      /* the most the SX1262 can do */
    HOPS_MIN      = 1,
    HOPS_MAX      = 7,
    PSK_MAX       = 32                       /* longest Meshtastic channel key (AES-256) */
};

/* Legal bands: name, lowest and highest frequency (Hz), duty cycle (percent of
 * an hour we may transmit, 100 = unlimited) and maximum power (dBm). */
const mesh_region_t mesh_regions[] = {
    { "UNSET",  0, 0, 0, 0 },
    { "EU_868", 869400000u, 869650000u, 10, 27 },
    { "EU_433", 433000000u, 434000000u, 10, 10 },
    { "UK_868", 869400000u, 869650000u, 10, 27 },
    { "US",     902000000u, 928000000u, 100, 30 },
    { "ANZ",    915000000u, 928000000u, 100, 30 },
};
const int mesh_n_regions = ARRAY_N(mesh_regions);

mesh_cfg_t mcfg;
mesh_self_t mesh_self;

/* Build "/int/mesh/<mt|mc>.<what>" in `buf`: each network keeps its own node
 * table and message log. During mesh_restart(), mcfg.mode can
 * already name the next network. The data still belongs to the running one. */
const char *mesh_file_path(const char *what, char *buf, size_t n)
{
    snprintf(buf, n, MESH_DIR "/%s.%s", mesh_proto() == &mesh_mc ? "mc" : "mt", what);
    return buf;
}

/* Fill mcfg with the factory settings and a freshly generated identity seed. */
static void cfg_defaults(void)
{
    uint8_t mix[32 + 6 + 4];                 /* entropy + MAC + time */

    memset(&mcfg, 0, sizeof mcfg);
    mcfg.magic = CFG_MAGIC;
    mcfg.power_dbm = 20;
    mcfg.hop_limit = 3;

    /* Meshtastic: the stock default channel (the one-byte key "1" selects the well-known default key) */
    mcfg.mt_nchan = 1;
    mcfg.mt_chan[0].psk[0] = 1;
    mcfg.mt_chan[0].psk_len = 1;
    mcfg.telemetry = 1;

    /* MQTT gateway: the public server and its public login */
    mcfg.mqtt_up = 1;
    bd_strlcpy(mcfg.mqtt_host, "mqtt.meshtastic.org", sizeof mcfg.mqtt_host);
    bd_strlcpy(mcfg.mqtt_user, "meshdev", sizeof mcfg.mqtt_user);
    bd_strlcpy(mcfg.mqtt_pass, "large4cats", sizeof mcfg.mqtt_pass);
    bd_strlcpy(mcfg.mqtt_root, "msh", sizeof mcfg.mqtt_root);

    /* MeshCore: the public channel */
    mcfg.mc_nchan = 1;
    bd_strlcpy(mcfg.mc_chan[0].name, "Public", sizeof mcfg.mc_chan[0].name);

    /* identity: hardware entropy, stirred with MAC and time */
    hal_entropy(mix, 32);
    hal_dev_mac(mix + 32);
    uint32_t t = hal_ms() ^ (uint32_t)time(NULL);
    memcpy(mix + 38, &t, 4);
    bd_sha256(mix, sizeof mix, mcfg.seed);
}

/* Force every field of mcfg into its valid range and terminate its strings:
 * the file may be damaged, and the SETUP page edits the struct directly.
 * An empty Meshtastic short name is filled from the device name. */
void mesh_cfg_fix(void)
{
    if (mcfg.mode > MESH_MC)
        mcfg.mode = MESH_OFF;
    if (mcfg.region >= mesh_n_regions)
        mcfg.region = 0;
    mcfg.power_dbm = (int8_t)CLAMP(mcfg.power_dbm, POWER_MIN_DBM, POWER_MAX_DBM);
    mcfg.hop_limit = (uint8_t)CLAMP(mcfg.hop_limit, HOPS_MIN, HOPS_MAX);
    mcfg.mt_nchan = (uint8_t)CLAMP(mcfg.mt_nchan, 1, MESH_CHANS);
    mcfg.mc_nchan = (uint8_t)CLAMP(mcfg.mc_nchan, 1, MESH_CHANS);

    for (int i = 0; i < MESH_CHANS; i++) {
        mcfg.mt_chan[i].name[sizeof mcfg.mt_chan[i].name - 1] = 0;
        mcfg.mc_chan[i].name[sizeof mcfg.mc_chan[i].name - 1] = 0;
        if (mcfg.mt_chan[i].psk_len > PSK_MAX)
            mcfg.mt_chan[i].psk_len = 0;
    }

    mcfg.short_name[4] = 0;
    mcfg.mqtt_host[sizeof mcfg.mqtt_host - 1] = 0;
    mcfg.mqtt_user[sizeof mcfg.mqtt_user - 1] = 0;
    mcfg.mqtt_pass[sizeof mcfg.mqtt_pass - 1] = 0;
    mcfg.mqtt_root[sizeof mcfg.mqtt_root - 1] = 0;

    /* first 4 printable, non-blank ASCII characters of the device name */
    if (!mcfg.short_name[0]) {
        int n = 0;
        for (const char *p = cfg.devname; *p && n < 4; p++) {
            if ((unsigned char)*p > 0x20 && (unsigned char)*p < 0x7F)
                mcfg.short_name[n++] = *p;
        }
        if (!n)
            memcpy(mcfg.short_name, "BDCK", 4);
    }
}

/* Write mcfg to its file. */
void mesh_cfg_save(void)
{
    fs_mkdir(MESH_DIR);
    fs_write_all(CFG_FILE, &mcfg, sizeof mcfg);
}

/* Read the settings file into mcfg. A missing file, or one with another size or
 * magic, is replaced by the defaults. The result is always range-checked. */
void mesh_cfg_load(void)
{
    size_t len = 0;
    char *data = fs_read_all(CFG_FILE, &len, sizeof mcfg);

    if (data && len == sizeof mcfg && ((mesh_cfg_t *)data)->magic == CFG_MAGIC) {
        memcpy(&mcfg, data, sizeof mcfg);
    } else {
        cfg_defaults();
        mesh_cfg_fix();
        mesh_cfg_save();
    }
    free(data);
    mesh_cfg_fix();
}

/* Derive our identity from mcfg.seed:
 *  - the Ed25519 key pair (MeshCore identity) straight from the seed;
 *  - the X25519 key pair (Meshtastic PKI) from SHA-256(seed || "bd-x25519\0"),
 *    clamped as Curve25519 private keys must be;
 * and fill in the device MAC and name. */
void mesh_identity_init(void)
{
    static const char x_label[10] = "bd-x25519";   /* 9 characters and the terminating zero */
    uint8_t hash[32];
    uint8_t tmp[32 + sizeof x_label];

    bd_ed25519_keypair(mcfg.seed, mesh_self.ed_pub, mesh_self.ed_prv);

    memcpy(tmp, mcfg.seed, 32);
    memcpy(tmp + 32, x_label, sizeof x_label);
    bd_sha256(tmp, sizeof tmp, hash);
    hash[0] &= 248;                          /* Curve25519 clamping: clear the 3 low bits, */
    hash[31] &= 127;                         /* clear the top bit, */
    hash[31] |= 64;                          /* set the one below it */
    memcpy(mesh_self.x_prv, hash, 32);
    bd_x25519_base(mesh_self.x_pub, mesh_self.x_prv);

    hal_dev_mac(mesh_self.mac);
    mesh_self.name = cfg.devname;
}
