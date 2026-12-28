/* BlackDeck - T-Deck Plus HAL: GPS receiver.
 *
 * The T-Deck Plus has a u-blox (or Quectel L76K) module on UART1. This file only switches it
 * on and off and passes the raw NMEA bytes on; parsing is in core/gps.c. A plain T-Deck has
 * no receiver: everything here is harmless without one. */
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/board.h"

#include "driver/uart.h"

#define GPS_UART UART_NUM_1
#define GPS_BAUD 38400                       /* first speed tried, see hal_gps_read() */
#define GPS_RX_BUF 2048                      /* UART driver receive buffer in bytes */
#define GPS_SILENCE_MS 3000                  /* no NMEA for this long: try the next baud rate */

static bool gps_on;                          /* receiver switched on by hal_gps_set() */

/* Send n raw bytes to the receiver. */
static void gps_send(const uint8_t *msg, int n)
{
    uart_write_bytes(GPS_UART, msg, (size_t)n);
}

/* Switch the receiver on (wake it up) or off (send it into backup mode). The UART driver is
 * installed on the first call. */
void hal_gps_set(bool on)
{
    static bool installed;
    if (!installed) {
        uart_config_t uc = { .baud_rate = GPS_BAUD, .data_bits = UART_DATA_8_BITS,
                             .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
                             .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
        if (uart_driver_install(GPS_UART, GPS_RX_BUF, 0, 0, NULL, 0) != ESP_OK)
            return;
        uart_param_config(GPS_UART, &uc);
        uart_set_pin(GPS_UART, PIN_GPS_TX, PIN_GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        installed = true;
    }
    if (on) {
        static const uint8_t wake[2] = { 0xFF, 0xFF };        /* any UART activity wakes a u-blox */
        gps_send(wake, 2);
        uart_flush_input(GPS_UART);
    } else {
        /* UBX-RXM-PMREQ: backup mode, no timeout, wake on UART RX. Plain T-Decks have no GPS; harmless.
         * Frame: sync 0xB5 0x62, class 0x02, id 0x41, length 16 (little-endian), 16 payload bytes
         * (version, reserved, duration = 0, flags = 0x06 backup + force, wake-up sources = 0x08 UART RX),
         * then the two checksum bytes computed below. */
        uint8_t m[24] = { 0xB5, 0x62, 0x02, 0x41, 0x10, 0x00,
                          0, 0, 0, 0, 0, 0, 0, 0, 0x06, 0, 0, 0, 0x08, 0, 0, 0 };
        uint8_t ck_a = 0, ck_b = 0;           /* 8-bit Fletcher checksum over class .. end of payload */
        for (int i = 2; i < 22; i++) {
            ck_a = (uint8_t)(ck_a + m[i]);
            ck_b = (uint8_t)(ck_b + ck_a);
        }
        m[22] = ck_a;
        m[23] = ck_b;
        gps_send(m, 24);
    }
    gps_on = on;
}

/* Read up to max bytes of NMEA text received since the last call into buf, without waiting.
 * Returns the number of bytes, 0 if there are none or the receiver is off. */
int hal_gps_read(char *buf, int max)
{
    /* GPS modules on T-Decks ship at different speeds (u-blox 38400, L76K 9600):
     * hop to the next rate whenever no NMEA '$' shows up for a few seconds. */
    static const int bauds[] = { GPS_BAUD, 9600, 115200 };
    static int baud_idx;
    static uint32_t last_ok;                  /* time of the last '$' or baud change; 0 = not started */
    if (!gps_on)
        return 0;
    int n = uart_read_bytes(GPS_UART, buf, (uint32_t)max, 0);
    uint32_t now = hal_ms();
    if (!last_ok)
        last_ok = now ? now : 1;
    if (n > 0 && memchr(buf, '$', (size_t)n)) {
        last_ok = now ? now : 1;
    } else if (now - last_ok > GPS_SILENCE_MS) {
        baud_idx = (baud_idx + 1) % ARRAY_N(bauds);
        uart_set_baudrate(GPS_UART, (uint32_t)bauds[baud_idx]);
        uart_flush_input(GPS_UART);
        last_ok = now ? now : 1;
    }
    return n > 0 ? n : 0;
}

/* True while the receiver is switched on: its UART needs the clocks, so no light sleep. */
bool board_gps_on(void)
{
    return gps_on;
}
