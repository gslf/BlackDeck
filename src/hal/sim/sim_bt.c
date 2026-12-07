/* BlackDeck - desktop simulator HAL: fake Bluetooth.
 *
 * Scanning returns a fixed list of neighbours. The phone-app link (hal_bt_link_*) is a
 * scriptable pipe to a fake phone, so the protocol modules can be tested without one:
 *   - the phone is connected (and already paired) from the start if BD_BT_LINK is set, or
 *     connects with the script command "btconn 1";
 *   - "bt HEX" makes it send a frame, "btpair CODE" makes it pair (see sim_script.c);
 *   - with BD_BT_LOG set, every frame sent to the phone is printed to stderr as "bt LEN:HEX"
 *     and battery level changes as "bt battery N". */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/sim/sim_i.h"

#define BT_QUEUE_LEN 8                       /* frames from the fake phone waiting (one slot stays free) */
#define BT_PHONE_ADDR "5C:F3:70:9A:21:4E"    /* address of the fake phone */

static bool bt_on;                           /* Bluetooth switched on */
static char bt_name[32];                     /* name given to hal_bt_set() */
static int bt_kind = BT_LINK_NONE;           /* BT_LINK_*: link service exposed */
static int bt_conn = -1;                     /* fake phone connected: 0 / 1; -1 = BD_BT_LINK not read yet */
static bool bt_secure;                       /* the fake phone has paired: its link is encrypted */
static uint32_t bt_passkey;                  /* passkey of a pairing in progress, 0 = none */
static int bt_bonds;                         /* phones "remembered" */
static int bt_batt = -1;                     /* level last given to hal_bt_battery() */
static struct {
    uint16_t len;
    uint8_t data[BT_FRAME_MAX];
} bt_queue[BT_QUEUE_LEN];                    /* ring buffer: read at head, write at tail */
static int bt_head, bt_tail;

/* True while the fake phone is connected (Bluetooth must be on). The first call reads
 * BD_BT_LINK: if set, the phone is connected and already paired. */
static bool bt_connected(void)
{
    if (bt_conn < 0) {
        bt_conn = getenv("BD_BT_LINK") != NULL;
        bt_secure = bt_conn;
        bt_bonds = bt_conn;
    }
    return bt_on && bt_conn;
}

/* Switch the fake Bluetooth on or off; the advertised name is only remembered. */
bool hal_bt_set(bool on, const char *name)
{
    bt_on = on;
    bd_strlcpy(bt_name, on && name ? name : "", sizeof bt_name);
    if (!on)
        bt_passkey = 0;
    return true;
}

/* Name being "advertised", "" while Bluetooth is off. */
void hal_bt_name(char *buf, int n)
{
    bd_strlcpy(buf, bt_name, (size_t)n);
}

/* Return the fixed list of neighbours after "scanning" for ms milliseconds; -1 if Bluetooth is off. */
int hal_bt_scan(hal_btdev_t *d, int max, int ms)
{
    static const hal_btdev_t fake[] = {
        { "Mi Band 7", { 0xC4, 0x12, 0x9A, 0x00, 0x21, 0x7E }, -60 },
        { "", { 0x5A, 0x33, 0x10, 0xAB, 0xCD, 0xEF }, -79 },
        { "JBL Flip 6", { 0x10, 0x28, 0x74, 0x55, 0x01, 0x02 }, -83 } };
    if (!bt_on)
        return -1;
    hal_sleep(ms);
    int n = MIN(max, ARRAY_N(fake));
    memcpy(d, fake, n * sizeof *d);
    return n;
}

/* Choose the link service (BT_LINK_*). Frames still queued for the old one are dropped. */
bool hal_bt_link(int kind)
{
    if (kind != bt_kind)
        bt_head = bt_tail = 0;
    bt_kind = kind;
    return true;
}

/* True while the fake phone is connected, paired and a link service is exposed. */
bool hal_bt_link_up(void)
{
    return bt_connected() && bt_secure && bt_kind != BT_LINK_NONE;
}

/* Hand out the next frame injected with the script command "bt"; 0 if there is none. */
int hal_bt_link_recv(uint8_t *buf, int max)
{
    if (!hal_bt_link_up() || bt_head == bt_tail)
        return 0;
    int n = MIN(bt_queue[bt_head].len, max);
    memcpy(buf, bt_queue[bt_head].data, (size_t)n);
    bt_head = (bt_head + 1) % BT_QUEUE_LEN;
    return n;
}

/* "Send" a frame to the phone: with BD_BT_LOG it is printed as "bt LEN:HEX". False if no
 * phone is connected or the frame is too long. */
bool hal_bt_link_send(const uint8_t *buf, int len)
{
    if (!hal_bt_link_up() || len <= 0 || len > BT_FRAME_MAX)
        return false;
    if (getenv("BD_BT_LOG")) {
        fprintf(stderr, "bt %d:", len);
        for (int i = 0; i < len; i++)
            fprintf(stderr, "%02x", buf[i]);
        fprintf(stderr, "\n");
    }
    return true;
}

/* Passkey of the pairing started with the script command "btpair", 0 if none. */
uint32_t hal_bt_passkey(void)
{
    return bt_on ? bt_passkey : 0;
}

/* The fake phone, while it is connected: its address and whether it has paired. */
bool hal_bt_peer(char *addr, int n, bool *secure)
{
    if (!bt_connected())
        return false;
    if (addr)
        bd_strlcpy(addr, BT_PHONE_ADDR, (size_t)n);
    if (secure)
        *secure = bt_secure;
    return true;
}

/* Number of phones "remembered"; -1 while Bluetooth is off, as on the device. */
int hal_bt_bonds(void)
{
    bt_connected();                           /* make sure BD_BT_LINK has been read */
    return bt_on ? bt_bonds : -1;
}

/* Forget the paired phone and disconnect it. */
void hal_bt_forget(void)
{
    bt_bonds = 0;
    bt_conn = 0;
    bt_secure = false;
    bt_passkey = 0;
}

/* Remember the battery level; with BD_BT_LOG a change is printed as "bt battery N". */
void hal_bt_battery(int pct)
{
    if (pct != bt_batt && getenv("BD_BT_LOG"))
        fprintf(stderr, "bt battery %d\n", pct);
    bt_batt = pct;
}

/* Script command "bt HEX": the fake phone sends a frame given as hex digits; dropped if the
 * queue is full. */
void sim_bt_inject(const char *hex)
{
    int n = 0, next = (bt_tail + 1) % BT_QUEUE_LEN;
    unsigned v;
    if (next == bt_head)
        return;
    while (n < BT_FRAME_MAX && sscanf(hex + 2 * n, "%2x", &v) == 1)
        bt_queue[bt_tail].data[n++] = (uint8_t)v;
    bt_queue[bt_tail].len = (uint16_t)n;
    bt_tail = next;
}

/* Script command "btconn 1|0": the fake phone connects (not paired unless it has paired
 * before) or disconnects. */
void sim_bt_connect(bool on)
{
    bt_connected();                           /* settle the initial state first */
    bt_conn = on;
    bt_secure = on && bt_bonds > 0;
    bt_passkey = 0;
    bt_head = bt_tail = 0;
}

/* Script command "btpair CODE": the fake phone (connected if it was not) starts pairing and
 * the device must show the passkey CODE; "btpair 0" completes the pairing: the phone is
 * remembered and its link is encrypted. */
void sim_bt_pair(uint32_t passkey)
{
    bt_connected();
    bt_conn = 1;
    if (passkey) {
        bt_passkey = passkey;
        return;
    }
    if (bt_passkey) {
        bt_bonds = 1;
        bt_secure = true;
    }
    bt_passkey = 0;
}
