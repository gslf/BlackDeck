#include "stream.h"
#include "core/bd.h"
#include "hal/hal.h"

#ifdef BD_TARGET_ESP
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

struct cw_worker {
    SemaphoreHandle_t lock, done;
};

void cw_lock(cw_tx *tx) { xSemaphoreTake(tx->worker->lock, portMAX_DELAY); }
void cw_unlock(cw_tx *tx) { xSemaphoreGive(tx->worker->lock); }

/* I2S is the sample clock. A blocking DMA write paces the producer even
 * when the foreground is drawing, scanning input or loading a dialog. */
static void produce(void *arg)
{
    cw_tx *tx = arg;
    int16_t block[CW_BLOCK];
    for (;;) {
        cw_lock(tx);
        bool stop = tx->stopping;
        if (stop) {
            tx->index = tx->count;
            engine_release(&tx->engine);
        }
        cw_generate(tx, block);
        bool finished = stop && !tx->engine.env;
        cw_unlock(tx);
        if (!hal_voice_write(block, CW_BLOCK)) {
            cw_lock(tx);
            tx->failed = true;
            cw_unlock(tx);
            break;
        }
        if (finished)
            break;
    }
    xSemaphoreGive(tx->worker->done);
    vTaskDelete(NULL);
}

static void cleanup(cw_tx *tx)
{
    struct cw_worker *w = tx->worker;
    if (w->done) vSemaphoreDelete(w->done);
    if (w->lock) vSemaphoreDelete(w->lock);
    free(w);
    tx->worker = NULL;
}

bool cw_stream_open(cw_tx *tx)
{
    struct cw_worker *w = tx->worker = calloc(1, sizeof *w);
    if (!w) return false;
    w->lock = xSemaphoreCreateMutex();
    w->done = xSemaphoreCreateBinary();
    if (w->lock && w->done && xTaskCreatePinnedToCore(produce, "cw-pcm", 4608, tx, 8, NULL, 1) == pdPASS)
        return true;
    cleanup(tx);
    return false;
}

bool cw_stream_step(cw_tx *tx)
{
    hal_sleep(2);  /* UI polling only. Audio never waits on this delay. */
    cw_lock(tx);
    bool ok = !tx->failed;
    cw_unlock(tx);
    return ok;
}

bool cw_stream_close(cw_tx *tx)
{
    cw_lock(tx);
    tx->stopping = true;
    cw_unlock(tx);
    xSemaphoreTake(tx->worker->done, portMAX_DELAY);
    cleanup(tx);
    return !tx->failed;
}

#else
/* The desktop simulator advances its virtual clock on each PCM write. */
void cw_lock(cw_tx *tx) {}
void cw_unlock(cw_tx *tx) {}
bool cw_stream_open(cw_tx *tx) { return true; }
bool cw_stream_step(cw_tx *tx)
{
    int16_t block[CW_BLOCK];
    cw_generate(tx, block);
    return hal_voice_write(block, CW_BLOCK);
}
bool cw_stream_close(cw_tx *tx)
{
    tx->index = tx->count;
    engine_release(&tx->engine);
    while (tx->engine.env)
        if (!cw_stream_step(tx)) return false;
    return true;
}
#endif
