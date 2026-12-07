/* BlackDeck - Bluetooth LE: the GATT services and the phone-app link (hal_bt_link_*).
 *
 * Always present while Bluetooth is on:
 *   Device Information (0x180A): manufacturer, model, firmware revision
 *   Battery (0x180F):            battery level in percent, read / notify
 * Plus at most one phone-app link service, chosen with hal_bt_link():
 *
 * Meshtastic (BT_LINK_MESHTASTIC). UUIDs from the official firmware, src/BluetoothCommon.h;
 * characteristics and their security flags as created in src/nimble/NimbleBluetooth.cpp
 * (PIN pairing modes); protocol from https://meshtastic.org/docs/development/device/client-api/
 *   ToRadio    write        one write = one ToRadio protobuf (up to 512 bytes)
 *   FromRadio  read         each read returns the next FromRadio protobuf; an empty value
 *                           means "nothing more": the phone reads until it gets one
 *   FromNum    read/notify  32-bit little-endian counter, bumped and notified for every frame
 *                           queued, which tells the phone to read FromRadio again
 *   LogRadio   read/notify  log records of the official firmware; present so that service
 *                           discovery finds what the app expects, never notified here
 * All of them require an encrypted, authenticated (passkey) link.
 *
 * MeshCore (BT_LINK_MESHCORE). Nordic UART style service as in the MeshCore repository,
 * src/helpers/esp32/SerialBLEInterface.cpp; docs/companion_protocol.md:
 *   RX  write        one write = one companion frame from the app (MAX_FRAME_SIZE 176 there)
 *   TX  read/notify  one notification = one companion frame to the app
 * Both require an encrypted, authenticated link (ESP_GATT_PERM_*_ENC_MITM there).
 *
 * The GATT table of NimBLE cannot change while the host runs: hal_ble.c restarts the stack
 * to switch service. Access callbacks run in the NimBLE host task, hal_bt_link_* in the main
 * task; frames cross through the queues of hal_ble_queue.c. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/hal_ble_i.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* 128-bit UUIDs, least significant byte first as NimBLE wants them */
/* Meshtastic service 6ba1b218-15a8-461f-9fa8-5dcae273eafd */
static const ble_uuid128_t MT_SVC_UUID = BLE_UUID128_INIT(
    0xfd, 0xea, 0x73, 0xe2, 0xca, 0x5d, 0xa8, 0x9f, 0x1f, 0x46, 0xa8, 0x15, 0x18, 0xb2, 0xa1, 0x6b);
/* ToRadio f75c76d2-129e-4dad-a1dd-7866124401e7 */
static const ble_uuid128_t MT_TORADIO_UUID = BLE_UUID128_INIT(
    0xe7, 0x01, 0x44, 0x12, 0x66, 0x78, 0xdd, 0xa1, 0xad, 0x4d, 0x9e, 0x12, 0xd2, 0x76, 0x5c, 0xf7);
/* FromRadio 2c55e69e-4993-11ed-b878-0242ac120002 */
static const ble_uuid128_t MT_FROMRADIO_UUID = BLE_UUID128_INIT(
    0x02, 0x00, 0x12, 0xac, 0x42, 0x02, 0x78, 0xb8, 0xed, 0x11, 0x93, 0x49, 0x9e, 0xe6, 0x55, 0x2c);
/* FromNum ed9da18c-a800-4f66-a670-aa7547e34453 */
static const ble_uuid128_t MT_FROMNUM_UUID = BLE_UUID128_INIT(
    0x53, 0x44, 0xe3, 0x47, 0x75, 0xaa, 0x70, 0xa6, 0x66, 0x4f, 0x00, 0xa8, 0x8c, 0xa1, 0x9d, 0xed);
/* LogRadio 5a3d6e49-06e6-4423-9944-e9de8cdf9547 */
static const ble_uuid128_t MT_LOGRADIO_UUID = BLE_UUID128_INIT(
    0x47, 0x95, 0xdf, 0x8c, 0xde, 0xe9, 0x44, 0x99, 0x23, 0x44, 0xe6, 0x06, 0x49, 0x6e, 0x3d, 0x5a);
/* MeshCore (Nordic UART) service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E, RX ...0002, TX ...0003 */
static const ble_uuid128_t MC_SVC_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t MC_RX_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t MC_TX_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);

/* 16-bit UUIDs assigned by the Bluetooth SIG */
#define UUID_SVC_DEVINFO     0x180A
#define UUID_SVC_BATTERY     0x180F
#define UUID_CHR_BATT_LEVEL  0x2A19
#define UUID_CHR_MODEL       0x2A24
#define UUID_CHR_FW_REV      0x2A26
#define UUID_CHR_MANUFACTURER 0x2A29

#define DIS_MANUFACTURER "LILYGO"
#define DIS_MODEL        "T-Deck Plus (BlackDeck)"

/* What a characteristic of the link services is, passed to the access callback as its argument */
enum { CHR_MT_TORADIO, CHR_MT_FROMRADIO, CHR_MT_FROMNUM, CHR_MT_LOGRADIO, CHR_MC_RX, CHR_MC_TX };

/* Security flags of the link characteristics: encrypted link, paired with a passkey */
#define F_READ_SEC  (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#define F_WRITE_SEC (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)

/* Queue storage. Meshtastic: the configuration download is dozens of small frames, which the
 * protocol side queues as fast as the phone reads them (hal_bt_link_send() reports "full" and
 * it retries); 8 KB holds 15 full-size frames or about a hundred typical ones. */
#define MT_TX_QUEUE_BYTES 8192
#define MT_RX_QUEUE_BYTES 2048               /* frames from the app wait one main-loop turn at most */
#define MC_RX_QUEUE_BYTES 1024               /* companion frames are at most 176 bytes */

/* A FromRadio read that finds the queue empty waits a little for the main task before it
 * answers "nothing more", if the link was active in the last MT_ACTIVE_MS: the official
 * firmware does the same (NimbleBluetooth.cpp, onRead) because an empty answer in the middle
 * of the configuration download confuses some clients. */
#define MT_ACTIVE_MS     3000
#define MT_READ_WAIT_MS  1000
#define MT_READ_STEP_MS  5

static int link_kind = BT_LINK_NONE;         /* link service in the running stack */
static ble_fq_t rx_q;                        /* frames from the phone, for hal_bt_link_recv() */
static ble_fq_t tx_q;                        /* Meshtastic: FromRadio frames waiting to be read */
static uint16_t h_batt, h_fromnum, h_mc_tx;  /* value handles of the characteristics we notify */
static volatile bool sub_fromnum, sub_mc_tx; /* the phone switched their notifications on */
static volatile uint32_t fromnum;            /* Meshtastic FromNum counter; never goes back */
static volatile bool fromnum_dirty;          /* a FromNum notification could not be sent yet */
static volatile uint32_t mt_active_until;    /* hal_ms() until which the Meshtastic link counts as active */
static uint8_t batt_pct = 100;               /* battery level reported until hal_bt_battery() says otherwise */
static uint8_t io_buf[BT_FRAME_MAX];         /* frame being moved by an access callback (host task only) */

/* ------------------------------------------------------------ access callbacks (host task) */

/* Read of a Device Information string; arg is the text. */
static int dis_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    const char *s = arg;
    return os_mbuf_append(ctxt->om, s, (uint16_t)strlen(s)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* Read of the battery level: one byte, percent. */
static int batt_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    return os_mbuf_append(ctxt->om, &batt_pct, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* A write from the phone: queue it as one frame for the main task. */
static int frame_written(struct ble_gatt_access_ctxt *ctxt)
{
    uint16_t len = 0;
    if (OS_MBUF_PKTLEN(ctxt->om) == 0 || OS_MBUF_PKTLEN(ctxt->om) > BT_FRAME_MAX)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if (ble_hs_mbuf_to_flat(ctxt->om, io_buf, sizeof io_buf, &len) != 0)
        return BLE_ATT_ERR_UNLIKELY;
    if (!ble_fq_put(&rx_q, io_buf, len))      /* the main task is not keeping up: let the phone know */
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    return 0;
}

/* Meshtastic FromRadio read: the next queued frame, or an empty value when there is none
 * (after a short wait while the link is active, see MT_READ_WAIT_MS). */
static int fromradio_read(struct ble_gatt_access_ctxt *ctxt)
{
    if ((int32_t)(mt_active_until - hal_ms()) > 0) {
        for (int waited = 0; waited < MT_READ_WAIT_MS && ble_fq_empty(&tx_q); waited += MT_READ_STEP_MS)
            vTaskDelay(pdMS_TO_TICKS(MT_READ_STEP_MS));
    }
    int n = ble_fq_get(&tx_q, io_buf, sizeof io_buf);
    if (n > 0)
        mt_active_until = hal_ms() + MT_ACTIVE_MS;
    return os_mbuf_append(ctxt->om, io_buf, (uint16_t)n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* Access to a characteristic of the link services; arg is its CHR_* kind. */
static int link_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint8_t num[4];
    switch ((int)(intptr_t)arg) {
    case CHR_MT_TORADIO:
        mt_active_until = hal_ms() + MT_ACTIVE_MS;
        return frame_written(ctxt);
    case CHR_MC_RX:
        return frame_written(ctxt);
    case CHR_MT_FROMRADIO:
        return fromradio_read(ctxt);
    case CHR_MT_FROMNUM: {
        uint32_t v = fromnum;                 /* 32 bits, little-endian (put_le32 in the firmware) */
        num[0] = (uint8_t)v;
        num[1] = (uint8_t)(v >> 8);
        num[2] = (uint8_t)(v >> 16);
        num[3] = (uint8_t)(v >> 24);
        return os_mbuf_append(ctxt->om, num, sizeof num) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    default:                                  /* LogRadio, MeshCore TX: nothing to read, data goes by notify */
        return 0;
    }
}

/* ----------------------------------------------------------------------- service tables */

static const struct ble_gatt_chr_def dis_chrs[] = {
    { .uuid = BLE_UUID16_DECLARE(UUID_CHR_MANUFACTURER), .access_cb = dis_access, .arg = DIS_MANUFACTURER,
      .flags = BLE_GATT_CHR_F_READ },
    { .uuid = BLE_UUID16_DECLARE(UUID_CHR_MODEL), .access_cb = dis_access, .arg = DIS_MODEL,
      .flags = BLE_GATT_CHR_F_READ },
    { .uuid = BLE_UUID16_DECLARE(UUID_CHR_FW_REV), .access_cb = dis_access, .arg = BD_VERSION,
      .flags = BLE_GATT_CHR_F_READ },
    { 0 }
};

static const struct ble_gatt_chr_def batt_chrs[] = {
    { .uuid = BLE_UUID16_DECLARE(UUID_CHR_BATT_LEVEL), .access_cb = batt_access, .val_handle = &h_batt,
      .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY },
    { 0 }
};

static const struct ble_gatt_chr_def mt_chrs[] = {
    { .uuid = &MT_TORADIO_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MT_TORADIO,
      .flags = F_WRITE_SEC },
    { .uuid = &MT_FROMRADIO_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MT_FROMRADIO,
      .flags = F_READ_SEC },
    { .uuid = &MT_FROMNUM_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MT_FROMNUM,
      .val_handle = &h_fromnum, .flags = F_READ_SEC | BLE_GATT_CHR_F_NOTIFY },
    { .uuid = &MT_LOGRADIO_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MT_LOGRADIO,
      .flags = F_READ_SEC | BLE_GATT_CHR_F_NOTIFY },
    { 0 }
};

static const struct ble_gatt_chr_def mc_chrs[] = {
    { .uuid = &MC_RX_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MC_RX, .flags = F_WRITE_SEC },
    { .uuid = &MC_TX_UUID.u, .access_cb = link_access, .arg = (void *)CHR_MC_TX, .val_handle = &h_mc_tx,
      .flags = F_READ_SEC | BLE_GATT_CHR_F_NOTIFY },
    { 0 }
};

/* The table given to NimBLE: Device Information, Battery, the link service if any, and the
 * terminating empty entry. NimBLE keeps the pointer, so it lives here. */
#define SVC_MAX 4
static struct ble_gatt_svc_def svcs[SVC_MAX];

/* Fill one entry of svcs[] as a primary service. */
static void svc_set(int i, const ble_uuid_t *uuid, const struct ble_gatt_chr_def *chrs)
{
    memset(&svcs[i], 0, sizeof svcs[i]);
    svcs[i].type = BLE_GATT_SVC_TYPE_PRIMARY;
    svcs[i].uuid = uuid;
    svcs[i].characteristics = chrs;
}

/* Register the services with a freshly initialised stack; kind (BT_LINK_*) selects the link
 * service, whose queues are allocated here. Returns false if NimBLE refuses the table or
 * there is no memory. */
bool ble_gatt_register(int kind)
{
    static const ble_uuid16_t dis_uuid = BLE_UUID16_INIT(UUID_SVC_DEVINFO);
    static const ble_uuid16_t batt_uuid = BLE_UUID16_INIT(UUID_SVC_BATTERY);
    int n = 0;
    bool ok = true;

    svc_set(n++, &dis_uuid.u, dis_chrs);
    svc_set(n++, &batt_uuid.u, batt_chrs);
    if (kind == BT_LINK_MESHTASTIC) {
        svc_set(n++, &MT_SVC_UUID.u, mt_chrs);
        ok = ble_fq_alloc(&rx_q, MT_RX_QUEUE_BYTES) && ble_fq_alloc(&tx_q, MT_TX_QUEUE_BYTES);
    } else if (kind == BT_LINK_MESHCORE) {
        svc_set(n++, &MC_SVC_UUID.u, mc_chrs);
        ok = ble_fq_alloc(&rx_q, MC_RX_QUEUE_BYTES);
    }
    memset(&svcs[n], 0, sizeof svcs[n]);
    h_batt = h_fromnum = h_mc_tx = 0;
    sub_fromnum = sub_mc_tx = fromnum_dirty = false;
    if (!ok || ble_gatts_count_cfg(svcs) != 0 || ble_gatts_add_svcs(svcs) != 0) {
        ble_gatt_unregister();
        return false;
    }
    link_kind = kind;
    return true;
}

/* The stack was stopped: no link service any more, release the queues. */
void ble_gatt_unregister(void)
{
    link_kind = BT_LINK_NONE;
    sub_fromnum = sub_mc_tx = fromnum_dirty = false;
    ble_fq_free(&rx_q);
    ble_fq_free(&tx_q);
}

/* BT_LINK_* of the link service in the running stack. */
int ble_gatt_link_kind(void)
{
    return link_kind;
}

/* Service UUID of the link service, which the phone apps look for in the advertisement
 * (MeshCore: docs/companion_protocol.md; Meshtastic: the firmware advertises it and the apps
 * filter their scan on it); NULL if there is none. */
const ble_uuid128_t *ble_gatt_link_uuid(void)
{
    if (link_kind == BT_LINK_MESHTASTIC)
        return &MT_SVC_UUID;
    if (link_kind == BT_LINK_MESHCORE)
        return &MC_SVC_UUID;
    return NULL;
}

/* A connection started or ended: frames of the previous one must not reach the next. */
void ble_gatt_conn_reset(void)
{
    sub_fromnum = sub_mc_tx = fromnum_dirty = false;
    mt_active_until = hal_ms();
    ble_fq_clear(&rx_q);
    ble_fq_clear(&tx_q);
}

/* The phone switched notifications of the characteristic with value handle attr_handle on
 * or off (also called when NimBLE restores the choice of a bonded phone). */
void ble_gatt_subscribed(uint16_t attr_handle, bool notify)
{
    if (link_kind == BT_LINK_MESHTASTIC && attr_handle == h_fromnum)
        sub_fromnum = notify;
    if (link_kind == BT_LINK_MESHCORE && attr_handle == h_mc_tx)
        sub_mc_tx = notify;
}

/* -------------------------------------------------------------- frame API (main task) */

/* Handle of the phone's connection if the link can carry frames: a link service is exposed
 * and the connection is encrypted. */
static bool link_conn(uint16_t *handle)
{
    bool secure = false;
    return link_kind != BT_LINK_NONE && ble_conn_get(handle, &secure) && secure;
}

/* Notify the current FromNum value to the phone, if it asked for notifications. A failure
 * (no buffer right now) is remembered and retried from hal_bt_link_recv(). */
static void fromnum_notify(uint16_t conn)
{
    uint32_t v = fromnum;
    uint8_t num[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fromnum_dirty = false;
    if (!sub_fromnum)
        return;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(num, sizeof num);
    if (!om || ble_gatts_notify_custom(conn, h_fromnum, om) != 0)
        fromnum_dirty = true;
}

/* True while a phone is connected to the link service over an encrypted link. */
bool hal_bt_link_up(void)
{
    uint16_t conn;
    return link_conn(&conn);
}

/* Next frame written by the phone (at most max bytes), 0 if there is none. */
int hal_bt_link_recv(uint8_t *buf, int max)
{
    uint16_t conn;
    if (!link_conn(&conn))
        return 0;
    if (fromnum_dirty)
        fromnum_notify(conn);
    return ble_fq_get(&rx_q, buf, max);
}

/* Send a frame to the phone. Returns false if it cannot be taken now (no phone, queue or
 * radio buffers full): the caller tries again later.
 *   Meshtastic: the frame waits in the FromRadio queue; FromNum is bumped and notified.
 *   MeshCore:   the frame goes out at once as a notification of TX, provided the phone has
 *               switched notifications on. A frame larger than the negotiated ATT payload
 *               (MTU - 3) can never be delivered whole: it is dropped (and true returned),
 *               unless the MTU is still the default, in which case the phone has probably
 *               not negotiated yet and the caller should retry. */
bool hal_bt_link_send(const uint8_t *buf, int len)
{
    uint16_t conn;
    if (!link_conn(&conn) || len <= 0 || len > BT_FRAME_MAX)
        return false;
    if (link_kind == BT_LINK_MESHTASTIC) {
        if (!ble_fq_put(&tx_q, buf, len))
            return false;
        fromnum++;
        mt_active_until = hal_ms() + MT_ACTIVE_MS;
        fromnum_notify(conn);
        return true;
    }
    if (!sub_mc_tx)
        return false;
    int mtu = ble_att_mtu(conn);
    if (len > mtu - 3)                        /* 3 = ATT notification header */
        return mtu > BLE_ATT_MTU_DFLT;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, (uint16_t)len);
    return om && ble_gatts_notify_custom(conn, h_mc_tx, om) == 0;
}

/* Set the level (0..100) the Battery Service reports; subscribed phones are notified when
 * it changes. */
void hal_bt_battery(int pct)
{
    uint8_t v = (uint8_t)CLAMP(pct, 0, 100);
    if (v == batt_pct)
        return;
    batt_pct = v;
    if (hal_ble_on() && h_batt)
        ble_gatts_chr_updated(h_batt);
}
