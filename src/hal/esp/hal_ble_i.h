/* BlackDeck - Bluetooth LE on the T-Deck: internal header of the hal_ble*.c files.
 *
 * The NimBLE host runs in its own task; the firmware calls the hal_bt_* API from the main
 * task. The files:
 *   hal_ble.c        switching the stack on and off, advertising, scanning
 *   hal_ble_conn.c   the connection to a phone: pairing with a passkey, bonds, who is connected
 *   hal_ble_gatt.c   the GATT services (Device Information, Battery, and the Meshtastic or
 *                    MeshCore phone-app link) and the hal_bt_link_* frame API
 *   hal_ble_queue.c  thread-safe frame queues between the host task and the main task */
#ifndef BD_HAL_BLE_I_H
#define BD_HAL_BLE_I_H
#include <stdbool.h>
#include <stdint.h>
#include "host/ble_hs.h"

/* ---- hal_ble.c ---- */
bool hal_ble_on(void);                       /* the stack is running (keeps hal_nap() out of light sleep) */
void ble_advertise(void);                    /* (re)start advertising; harmless if it cannot start now */

/* ---- hal_ble_conn.c ---- */
void ble_conn_setup(void);                   /* set the pairing policy; call before the host task starts */
void ble_conn_synced(void);                  /* the host is ready: count the stored bonds */
void ble_conn_reset(void);                   /* the stack was stopped: no connection, bonds unknown */
int  ble_conn_event(struct ble_gap_event *ev, void *arg);   /* GAP callback of the advertising / connection */
bool ble_conn_get(uint16_t *handle, bool *secure);          /* connection handle + encrypted; false if none */

/* ---- hal_ble_gatt.c ---- */
bool ble_gatt_register(int kind);            /* add the services (link service BT_LINK_*) to a fresh stack */
void ble_gatt_unregister(void);              /* the stack was stopped: free the link queues */
int  ble_gatt_link_kind(void);               /* BT_LINK_* registered in the running stack */
const ble_uuid128_t *ble_gatt_link_uuid(void);   /* its service UUID for the advertisement, NULL if none */
void ble_gatt_conn_reset(void);              /* a connection started or ended: drop queued frames */
void ble_gatt_subscribed(uint16_t attr_handle, bool notify);   /* the phone (un)subscribed a notification */

/* ---- hal_ble_queue.c ---- */
/* A first-in first-out queue of frames (byte strings of 1..65535 bytes) in a ring buffer. */
typedef struct {
    uint8_t *buf;                            /* storage, NULL while not allocated */
    int size;                                /* bytes of storage */
    int head, used;                          /* read position; bytes in use (2-byte length + data per frame) */
} ble_fq_t;
bool ble_fq_alloc(ble_fq_t *q, int bytes);   /* give the queue `bytes` of storage; false if out of memory */
void ble_fq_free(ble_fq_t *q);               /* release the storage; the queue then refuses frames */
void ble_fq_clear(ble_fq_t *q);              /* drop every frame */
bool ble_fq_put(ble_fq_t *q, const uint8_t *data, int len);   /* false if it does not fit */
int  ble_fq_get(ble_fq_t *q, uint8_t *out, int max);          /* next frame (cut to max), 0 if none */
bool ble_fq_empty(ble_fq_t *q);

#endif
