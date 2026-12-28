/* BlackDeck - LoRa radio of the T-Deck: the radio task and the hal_lora_* API.
 *
 * One small task owns the chip: it sleeps on the DIO1 interrupt, moves received
 * packets into a queue and sends what the main task hands over, so nothing is
 * lost while an app is busy. The SPI bus lock of ESP-IDF arbitrates with the LCD.
 *
 * The main task never touches the chip itself: it posts requests (start, stop, send) to the
 * radio task and reads received packets from the queue. The chip-level code is in sx1262.c. */
#include <string.h>
#include "hal/hal.h"
#include "flavours/tdeck/board.h"
#include "flavours/tdeck/sx1262.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define RX_QUEUE_LEN 6                       /* received packets waiting for hal_lora_recv() */
#define REQ_QUEUE_LEN 3                      /* requests waiting for the radio task */
#define RX_BUSY_MS 3000                      /* a detected preamble marks the channel busy this long */
#define TX_WATCHDOG_MS 8000                  /* a transmission still not done after this is given up */

/* A received packet with its signal report. */
typedef struct {
    uint8_t len;
    int16_t rssi;                            /* dBm */
    int8_t snr;                              /* dB */
    uint8_t data[SX_MAX_PACKET];
} rx_t;

/* A request from the main task to the radio task. */
typedef struct {
    uint8_t op, len;                         /* OP_*, payload length for OP_SEND */
    uint8_t data[SX_MAX_PACKET];             /* payload for OP_SEND */
    hal_lora_cfg_t cfg;                      /* parameters for OP_START */
} req_t;
enum { OP_START, OP_STOP, OP_SEND };

static QueueHandle_t rx_queue, req_queue;
static SemaphoreHandle_t irq_sem;            /* given by the DIO1 interrupt, and to hand over a request */
static SemaphoreHandle_t done_sem;           /* given by the task when an OP_START / OP_STOP is finished */
static TaskHandle_t radio_task_handle;       /* NULL until the driver is up */
static volatile bool radio_on;               /* configured and listening */
static volatile bool sending;                /* a packet is queued or on the air */
static volatile bool found;                  /* a chip answered at least once */
static volatile bool reply_ok;               /* result of the last OP_START / OP_STOP */
static volatile uint32_t rx_busy_until;      /* a packet seems to be arriving until this time (0 = no) */
static volatile uint32_t tx_started;         /* when the current transmission was handed over */

/* Milliseconds since boot. */
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Radio task: handle whatever the chip reports. Received packets go to rx_queue; after a
 * transmission (or a timeout while sending) the chip returns to listening. */
static void on_irq(void)
{
    uint16_t f = sx_get_irq();
    if (!f)
        return;
    SX_CMD(C_CLR_IRQ, (uint8_t)(f >> 8), (uint8_t)f);
    if (f & (IRQ_PREAMBLE | IRQ_HDR_VALID))
        rx_busy_until = now_ms() + RX_BUSY_MS;
    if (f & (IRQ_HDR_ERR | IRQ_CRC_ERR | IRQ_TIMEOUT))
        rx_busy_until = 0;
    if (f & IRQ_RX_DONE) {
        rx_busy_until = 0;
        uint8_t st[2] = { 0, 0 };              /* payload length, offset in the chip's buffer */
        uint8_t ps[3] = { 0, 0, 0 };           /* packet status: RSSI, SNR, signal RSSI */
        if (!(f & (IRQ_CRC_ERR | IRQ_HDR_ERR)) && sx_query(C_GET_RX_BUF, st, 2) && st[0]) {
            static rx_t pkt;                   /* task-private scratch */
            /* ReadBuffer transfer: opcode, offset, status, then the payload */
            static uint8_t tx[SX_MAX_PACKET + 3], rx[SX_MAX_PACKET + 3];
            memset(tx, 0, sizeof tx);
            tx[0] = C_READ_BUF;
            tx[1] = st[1];
            if (sx_xfer(tx, rx, st[0] + 3)) {
                pkt.len = st[0];
                memcpy(pkt.data, rx + 3, st[0]);
                sx_query(C_GET_PKT_STATUS, ps, 3);
                pkt.rssi = (int16_t)(-(int)ps[0] / 2);         /* reported as -dBm * 2 */
                pkt.snr = (int8_t)((int8_t)ps[1] / 4);         /* reported in quarter dB, signed */
                xQueueSend(rx_queue, &pkt, 0); /* queue full: the oldest stay, this one is dropped */
            }
        }
    }
    if (f & IRQ_TX_DONE) {
        sending = false;
        sx_listen();
    } else if (sending && (f & IRQ_TIMEOUT)) {
        sending = false;
        sx_listen();
    }
}

/* The radio task: wait for an interrupt (or a poll timeout), service the chip, then carry out
 * the requests of the main task. */
static void radio_task(void *arg)
{
    static req_t req;
    (void)arg;
    for (;;) {
        xSemaphoreTake(irq_sem, pdMS_TO_TICKS(radio_on ? 50 : 1000));
        if (radio_on)
            on_irq();
        if (radio_on && sending && now_ms() - tx_started > TX_WATCHDOG_MS) {   /* stuck: start over */
            sending = false;
            sx_configure(&sx_cfg);
        }
        while (xQueueReceive(req_queue, &req, 0) == pdTRUE) {
            if (req.op == OP_START) {
                radio_on = false;
                sending = false;
                reply_ok = sx_configure(&req.cfg);
                radio_on = found = reply_ok;
                xSemaphoreGive(done_sem);
            } else if (req.op == OP_STOP) {
                radio_on = false;
                sending = false;
                if (sx_reset()) {
                    SX_CMD(C_SET_STANDBY, 0x00);
                    SX_CMD(C_SET_SLEEP, 0x00); /* cold start: configuration is lost, lowest current */
                    found = true;
                    reply_ok = true;
                } else {
                    reply_ok = false;
                }
                xSemaphoreGive(done_sem);
            } else if (req.op == OP_SEND && !radio_on) {
                sending = false;
            } else if (req.op == OP_SEND) {
                SX_CMD(C_SET_STANDBY, 0x00);
                sx_set_packet(req.len);
                static uint8_t frame[SX_MAX_PACKET + 3];
                frame[0] = C_WRITE_BUF;
                frame[1] = 0;                  /* buffer offset */
                memcpy(frame + 2, req.data, req.len);
                sx_xfer(frame, NULL, req.len + 2);
                SX_CMD(C_CLR_IRQ, 0xFF, 0xFF);
                tx_started = now_ms();
                SX_CMD(C_SET_TX, 0x00, 0x00, 0x00);            /* no timeout */
            }
        }
    }
}

/* DIO1 rising edge: the chip has something to report, wake the radio task. */
static void IRAM_ATTR dio1_isr(void *arg)
{
    BaseType_t hp = pdFALSE;
    (void)arg;
    xSemaphoreGiveFromISR(irq_sem, &hp);
    if (hp)
        portYIELD_FROM_ISR();
}

/* Bring the driver up on first use: SPI device, pins, queues and the radio task. Returns
 * false if that failed; it is tried only once. */
static bool ensure(void)
{
    static bool tried;
    if (radio_task_handle)
        return true;
    if (tried)
        return false;
    tried = true;
#ifdef BD_QEMU
    return false;                              /* no SPI2 in the emulator */
#endif
    spi_device_interface_config_t dc = { .clock_speed_hz = 4 * 1000 * 1000, .mode = 0,
                                         .spics_io_num = PIN_LORA_CS, .queue_size = 1 };
    if (spi_bus_add_device(SPI2_HOST, &dc, &sx_dev) != ESP_OK) {
        sx_dev = NULL;
        return false;
    }
    gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_LORA_BUSY, .mode = GPIO_MODE_INPUT };
    gpio_config_t out = { .pin_bit_mask = 1ULL << PIN_LORA_RST, .mode = GPIO_MODE_OUTPUT };
    gpio_config_t irq = { .pin_bit_mask = 1ULL << PIN_LORA_DIO1, .mode = GPIO_MODE_INPUT,
                          .pull_down_en = GPIO_PULLDOWN_ENABLE, .intr_type = GPIO_INTR_POSEDGE };
    gpio_set_level(PIN_LORA_RST, 1);
    gpio_config(&in);
    gpio_config(&out);
    gpio_config(&irq);
    gpio_sleep_sel_dis(PIN_LORA_RST);          /* hold reset high through light sleep */
    rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(rx_t));
    req_queue = xQueueCreate(REQ_QUEUE_LEN, sizeof(req_t));
    irq_sem = xSemaphoreCreateBinary();
    done_sem = xSemaphoreCreateBinary();
    if (!rx_queue || !req_queue || !irq_sem || !done_sem)
        return false;
    gpio_isr_handler_add(PIN_LORA_DIO1, dio1_isr, NULL);
    if (xTaskCreate(radio_task, "lora", 4096, NULL, 6, &radio_task_handle) != pdPASS) {
        radio_task_handle = NULL;
        return false;
    }
    return true;
}

/* Post OP_START (with configuration c) or OP_STOP to the radio task and wait for the result. */
static bool request(int op, const hal_lora_cfg_t *c)
{
    static req_t req;                          /* main task only */
    if (!ensure())
        return false;
    req.op = (uint8_t)op;
    req.len = 0;
    if (c)
        req.cfg = *c;
    xSemaphoreTake(done_sem, 0);               /* drop a stale "done" of a request that timed out */
    if (xQueueSend(req_queue, &req, pdMS_TO_TICKS(200)) != pdTRUE)
        return false;
    xSemaphoreGive(irq_sem);                   /* wake the task */
    if (xSemaphoreTake(done_sem, pdMS_TO_TICKS(2000)) != pdTRUE)
        return false;
    return reply_ok;
}

/* Configure the radio and start listening. Returns false if there is no radio or the
 * configuration is invalid. */
bool hal_lora_start(const hal_lora_cfg_t *c)
{
    return request(OP_START, c);
}

/* Stop the radio and put the chip to sleep. Returns 1 if a radio was found, 0 if not. */
int hal_lora_sleep(void)
{
    return request(OP_STOP, NULL) ? 1 : 0;
}

/* True while the radio is listening; hal_nap() then stays out of light sleep. */
bool hal_lora_active(void)
{
    return radio_on;
}

/* Queue the len bytes at buf (1..255) for transmission. Returns false if the radio is off or
 * still sending the previous packet. The radio goes back to listening when it is done. */
bool hal_lora_send(const uint8_t *buf, int len)
{
    static req_t req;
    if (!radio_on || sending || len < 1 || len > SX_MAX_PACKET || !radio_task_handle)
        return false;
    req.op = OP_SEND;
    req.len = (uint8_t)len;
    memcpy(req.data, buf, (size_t)len);
    tx_started = now_ms();
    sending = true;                            /* until TX_DONE (or the 8 s watchdog) */
    if (xQueueSend(req_queue, &req, 0) != pdTRUE) {
        sending = false;
        return false;
    }
    xSemaphoreGive(irq_sem);
    return true;
}

/* Fetch the next received packet into buf (at most max bytes; longer packets are cut).
 * rssi (dBm) and snr_db may be NULL. Returns the number of bytes, 0 if nothing is waiting. */
int hal_lora_recv(uint8_t *buf, int max, int *rssi, int *snr_db)
{
    static rx_t pkt;
    if (!rx_queue || xQueueReceive(rx_queue, &pkt, 0) != pdTRUE)
        return 0;
    int n = pkt.len > max ? max : pkt.len;
    memcpy(buf, pkt.data, (size_t)n);
    if (rssi)
        *rssi = pkt.rssi;
    if (snr_db)
        *snr_db = pkt.snr;
    return n;
}

/* True while we are transmitting or a packet appears to be arriving. */
bool hal_lora_busy(void)
{
    uint32_t until = rx_busy_until;
    return sending || (until && (int32_t)(until - now_ms()) > 0);
}
