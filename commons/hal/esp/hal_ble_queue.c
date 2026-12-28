/* BlackDeck - Bluetooth LE: frame queues between the NimBLE host task and the main task.
 *
 * Frames of the phone-app link cross tasks in both directions: a write from the phone arrives
 * in the host task and is read by the main task (hal_bt_link_recv), a frame for the phone is
 * queued by the main task (hal_bt_link_send) and fetched by the host task when the phone
 * reads. Each queue is a ring buffer of length-prefixed frames, so many small frames or a
 * few large ones fit in the same storage. One mutex guards all queues: they are tiny and
 * rarely contended. Storage comes from PSRAM when there is some. */
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "core/bd.h"
#include "hal/esp/hal_ble_i.h"

#define FQ_LEN_BYTES 2                       /* each frame is stored as a 16-bit length, then its bytes */

static SemaphoreHandle_t fq_lock;            /* guards every queue; created on first use, never deleted */

/* Take the queue lock, creating it on the first call (made by the main task before the host
 * task exists, so the creation itself cannot race). */
static void lock(void)
{
    if (!fq_lock)
        fq_lock = xSemaphoreCreateMutex();
    if (fq_lock)
        xSemaphoreTake(fq_lock, portMAX_DELAY);
}

/* Release the queue lock. */
static void unlock(void)
{
    if (fq_lock)
        xSemaphoreGive(fq_lock);
}

/* Copy n bytes into the ring at position pos (wrapping at the end of the storage). */
static void ring_write(ble_fq_t *q, int pos, const uint8_t *src, int n)
{
    int first = MIN(n, q->size - pos);
    memcpy(q->buf + pos, src, (size_t)first);
    memcpy(q->buf, src + first, (size_t)(n - first));
}

/* Copy n bytes out of the ring from position pos (wrapping at the end of the storage). */
static void ring_read(const ble_fq_t *q, int pos, uint8_t *dst, int n)
{
    int first = MIN(n, q->size - pos);
    memcpy(dst, q->buf + pos, (size_t)first);
    memcpy(dst + first, q->buf, (size_t)(n - first));
}

/* Give the queue `bytes` of storage (replacing any it had) and empty it. Returns false if
 * there is no memory; the queue then refuses every frame. */
bool ble_fq_alloc(ble_fq_t *q, int bytes)
{
    uint8_t *buf = heap_caps_malloc((size_t)bytes, MALLOC_CAP_SPIRAM);
    if (!buf)
        buf = malloc((size_t)bytes);          /* no PSRAM: fall back to the internal heap */
    lock();
    free(q->buf);
    q->buf = buf;
    q->size = buf ? bytes : 0;
    q->head = q->used = 0;
    unlock();
    return buf != NULL;
}

/* Release the storage of the queue. */
void ble_fq_free(ble_fq_t *q)
{
    lock();
    free(q->buf);
    q->buf = NULL;
    q->size = q->head = q->used = 0;
    unlock();
}

/* Drop every queued frame. */
void ble_fq_clear(ble_fq_t *q)
{
    lock();
    q->head = q->used = 0;
    unlock();
}

/* Append a frame of len bytes (1..65535). Returns false if the queue has no room for it. */
bool ble_fq_put(ble_fq_t *q, const uint8_t *data, int len)
{
    bool ok = false;
    lock();
    if (q->buf && len > 0 && len <= 0xFFFF && q->used + FQ_LEN_BYTES + len <= q->size) {
        uint8_t hdr[FQ_LEN_BYTES] = { (uint8_t)(len & 0xFF), (uint8_t)(len >> 8) };
        int tail = (q->head + q->used) % q->size;
        ring_write(q, tail, hdr, FQ_LEN_BYTES);
        ring_write(q, (tail + FQ_LEN_BYTES) % q->size, data, len);
        q->used += FQ_LEN_BYTES + len;
        ok = true;
    }
    unlock();
    return ok;
}

/* Remove the oldest frame and copy it to out (at most max bytes; a longer frame is cut).
 * Returns the number of bytes copied, 0 if the queue is empty. */
int ble_fq_get(ble_fq_t *q, uint8_t *out, int max)
{
    int n = 0;
    lock();
    if (q->buf && q->used >= FQ_LEN_BYTES) {
        uint8_t hdr[FQ_LEN_BYTES];
        ring_read(q, q->head, hdr, FQ_LEN_BYTES);
        int len = hdr[0] | (hdr[1] << 8);
        n = MIN(len, max);
        ring_read(q, (q->head + FQ_LEN_BYTES) % q->size, out, n);
        q->head = (q->head + FQ_LEN_BYTES + len) % q->size;
        q->used -= FQ_LEN_BYTES + len;
    }
    unlock();
    return n;
}

/* True if no frame is waiting. */
bool ble_fq_empty(ble_fq_t *q)
{
    lock();
    bool empty = q->used == 0;
    unlock();
    return empty;
}
