/* BlackDeck - Bluetooth LE: the connection to a phone - pairing, bonds, who is connected.
 *
 * One phone (central) can be connected at a time. The link services demand an encrypted,
 * authenticated link, so the phone has to pair: the device shows a random 6-digit passkey
 * (hal_bt_passkey(), displayed by core/bt.c) and the user types it on the phone. That is
 * what both apps expect: the official Meshtastic firmware pairs with bonding, MITM
 * protection, Secure Connections and "display only" I/O (src/nimble/NimbleBluetooth.cpp),
 * MeshCore with ESP_LE_AUTH_REQ_SC_MITM_BOND and a PIN (src/helpers/esp32/SerialBLEInterface.cpp).
 * Bonds (the keys of paired phones) are kept by NimBLE in NVS (CONFIG_BT_NIMBLE_NVS_PERSIST),
 * so a phone pairs once; when the store is full the oldest bond makes room.
 *
 * The GAP callback runs in the NimBLE host task; the state it leaves behind is read by the
 * main task through the small volatile variables below. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/hal_ble_i.h"

#include "esp_random.h"
#include "host/ble_store.h"

#define PASSKEY_MIN   100000u                /* passkeys are drawn from 100000..999999, like the official */
#define PASSKEY_SPAN  900000u                /* firmwares do: always six digits, and 0 can mean "none" */

void ble_store_config_init(void);            /* NimBLE's key store (store/config); it has no public header */

static volatile bool connected;              /* a phone is connected */
static volatile bool encrypted;              /* ...and its link is encrypted */
static volatile uint16_t conn_handle;        /* handle of that connection */
static volatile uint32_t passkey;            /* passkey of the pairing in progress, 0 = none */
static volatile int bonds = -1;              /* phones remembered, -1 = not known (stack off) */
static uint8_t peer_addr[6];                 /* identity address of the phone, least significant byte first */

/* Set the pairing policy in the host configuration. Call after nimble_port_init() and before
 * the host task starts. */
void ble_conn_setup(void)
{
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;        /* we show a passkey, the phone types it */
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;    /* store full: drop the oldest bond */
    ble_store_config_init();
}

/* Count the bonds in the store. */
static void bonds_count(void)
{
    int n = 0;
    bonds = ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &n) == 0 ? n : 0;
}

/* The host is ready: the key store can be read. */
void ble_conn_synced(void)
{
    bonds_count();
}

/* The stack was stopped: nothing is connected and the store cannot be asked. */
void ble_conn_reset(void)
{
    connected = encrypted = false;
    passkey = 0;
    bonds = -1;
}

/* Read the security state of the connection into `encrypted`. */
static void security_read(uint16_t handle)
{
    struct ble_gap_conn_desc desc;
    encrypted = ble_gap_conn_find(handle, &desc) == 0 && desc.sec_state.encrypted;
}

/* A phone connected: remember it. For MeshCore pairing is requested at once, because that
 * app only talks to a device it has paired with (the reference firmware counts a client as
 * connected when authentication completes); the Meshtastic app starts pairing itself when
 * its first access to the service is refused as unauthenticated. */
static void on_connect(uint16_t handle)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(handle, &desc) == 0)
        memcpy(peer_addr, desc.peer_id_addr.val, sizeof peer_addr);
    else
        memset(peer_addr, 0, sizeof peer_addr);
    ble_gatt_conn_reset();
    conn_handle = handle;
    encrypted = false;
    passkey = 0;
    connected = true;
    if (ble_gatt_link_kind() == BT_LINK_MESHCORE)
        ble_gap_security_initiate(handle);
}

/* GAP callback of the advertisement and of the connection that comes out of it. */
int ble_conn_event(struct ble_gap_event *ev, void *arg)
{
    struct ble_gap_conn_desc desc;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0)
            on_connect(ev->connect.conn_handle);
        else
            ble_advertise();                  /* the attempt failed: be visible again */
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        connected = encrypted = false;
        passkey = 0;
        ble_gatt_conn_reset();
        ble_advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        ble_advertise();
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = { .action = BLE_SM_IOACT_DISP };
            io.passkey = PASSKEY_MIN + esp_random() % PASSKEY_SPAN;
            if (ble_sm_inject_io(ev->passkey.conn_handle, &io) == 0)
                passkey = io.passkey;         /* core/bt.c puts it on the screen */
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:            /* pairing or re-encryption with a stored bond ended */
        passkey = 0;
        if (ev->enc_change.status == 0) {
            security_read(ev->enc_change.conn_handle);
            bonds_count();
        } else {                              /* wrong passkey, or the phone uses a bond we forgot */
            ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* a phone we have a bond with pairs again (it forgot us): replace the old bond */
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0)
            ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_SUBSCRIBE:
        ble_gatt_subscribed(ev->subscribe.attr_handle, ev->subscribe.cur_notify);
        break;
    default:
        break;
    }
    return 0;
}

/* The current connection: its handle and whether it is encrypted. False if there is none. */
bool ble_conn_get(uint16_t *handle, bool *secure)
{
    if (!connected)
        return false;
    *handle = conn_handle;
    *secure = encrypted;
    return true;
}

/* Passkey the user must type on the phone that is pairing right now, 0 if none. */
uint32_t hal_bt_passkey(void)
{
    return passkey;
}

/* True while a phone is connected. addr (n bytes, may be NULL) receives its address as
 * "AA:BB:CC:DD:EE:FF", *secure (may be NULL) whether the link is encrypted. */
bool hal_bt_peer(char *addr, int n, bool *secure)
{
    if (!connected)
        return false;
    if (addr) {
        const uint8_t *a = peer_addr;
        snprintf(addr, (size_t)n, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
    }
    if (secure)
        *secure = encrypted;
    return true;
}

/* Number of paired phones remembered; -1 while Bluetooth is off (the store is not loaded). */
int hal_bt_bonds(void)
{
    return bonds;
}

/* Forget every paired phone and disconnect the current one. Works only while Bluetooth is
 * on. Called from the main task: the store is not locked against the host task, which uses
 * it only during the few moments a phone pairs or reconnects. */
void hal_bt_forget(void)
{
    if (!hal_ble_on())
        return;
    ble_store_clear();
    bonds = 0;
    if (connected)
        ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
}
