/* BlackDeck - SX1262 LoRa chip driver for the T-Deck (the chip shares SPI2 with the display and SD).
 *
 * Wiring (LilyGO utilities.h, Meshtastic and MeshCore T-Deck variants agree):
 * NSS 9, RESET 17, BUSY 13, DIO1 45, TCXO on DIO3 at 1.8 V, DIO2 drives the RF switch.
 *
 * This file is the chip level: SPI transactions, the command set, reset and the full
 * configuration sequence. Who calls it when is decided by the radio task in hal_lora.c. */
#include <string.h>
#include "hal/hal.h"
#include "flavours/tdeck/board.h"
#include "flavours/tdeck/sx1262.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Registers written directly (datasheet chapter 12 and the workarounds of chapter 15) */
enum {
    REG_IQ_POLARITY = 0x0736,
    REG_SYNC_WORD_MSB = 0x0740,              /* LoRa sync word, two bytes */
    REG_SYNC_WORD_LSB = 0x0741,
    REG_TX_MODULATION = 0x0889,
    REG_RX_GAIN = 0x08AC,
    REG_TX_CLAMP = 0x08D8,
    REG_OCP = 0x08E7                         /* over-current protection */
};

#define SX_XTAL_HZ 32000000u                 /* crystal frequency the RF frequency steps derive from */

spi_device_handle_t sx_dev;
hal_lora_cfg_t sx_cfg;

/* Wait until the chip is ready for the next command (BUSY low). Returns false after ~300 ms. */
bool sx_wait_busy(void)
{
    for (int i = 0; i < 300; i++) {            /* up to ~300 ms (calibration takes a few) */
        if (!gpio_get_level(PIN_LORA_BUSY))
            return true;
        if (i < 20)
            esp_rom_delay_us(100);             /* usually it is a matter of microseconds: spin first */
        else
            vTaskDelay(1);
    }
    return false;
}

/* one SPI transaction: tx[0..n) out, same bytes in (rx may be NULL) */
bool sx_xfer(const uint8_t *tx, uint8_t *rx, int n)
{
    if (!sx_dev || !sx_wait_busy())
        return false;
    spi_transaction_t t = { .length = (size_t)n * 8, .tx_buffer = tx, .rx_buffer = rx };
    return spi_device_polling_transmit(sx_dev, &t) == ESP_OK;
}

/* Send command op followed by n argument bytes (at most 15). Usually called through SX_CMD(). */
bool sx_cmd(uint8_t op, const uint8_t *arg, int n)
{
    uint8_t b[16] = { op };
    if (n > 15)
        return false;
    if (n)
        memcpy(b + 1, arg, (size_t)n);
    return sx_xfer(b, NULL, n + 1);
}

/* Send a "get" command and read n answer bytes (at most 8) into out; the status byte the chip
 * sends first is skipped. */
bool sx_query(uint8_t op, uint8_t *out, int n)
{
    uint8_t tx[10] = { op }, rx[10];
    if (n > 8 || !sx_xfer(tx, rx, n + 2))
        return false;
    memcpy(out, rx + 2, (size_t)n);
    return true;
}

/* Write one byte to the register at address reg. */
static void sx_write_reg(uint16_t reg, uint8_t v)
{
    SX_CMD(C_WRITE_REG, (uint8_t)(reg >> 8), (uint8_t)reg, v);
}

/* Read one byte from the register at address reg (0 if the transfer fails). */
static uint8_t sx_read_reg(uint16_t reg)
{
    uint8_t tx[5] = { C_READ_REG, (uint8_t)(reg >> 8), (uint8_t)reg }, rx[5] = { 0 };
    sx_xfer(tx, rx, 5);
    return rx[4];                              /* after opcode, address (2) and status */
}

/* Pending interrupt flags (IRQ_*), 0 if the chip does not answer. */
uint16_t sx_get_irq(void)
{
    uint8_t b[2] = { 0, 0 };
    sx_query(C_GET_IRQ, b, 2);
    return (uint16_t)(b[0] << 8 | b[1]);
}

/* Set the packet format: configured preamble, explicit header, CRC, and len = the payload
 * length to send (or the longest payload to accept when receiving). */
void sx_set_packet(int len)
{
    SX_CMD(C_SET_PKT, (uint8_t)(sx_cfg.preamble >> 8), (uint8_t)sx_cfg.preamble, 0x00 /* explicit header */,
           (uint8_t)len, 0x01 /* CRC on */, 0x00 /* standard IQ */);
}

/* Go (back) to continuous receive. */
void sx_listen(void)
{
    sx_set_packet(SX_MAX_PACKET);
    SX_CMD(C_CLR_IRQ, 0xFF, 0xFF);
    SX_CMD(C_SET_RX, 0xFF, 0xFF, 0xFF);        /* continuous */
}

/* Hardware-reset the chip and check that something answers on the bus. */
bool sx_reset(void)
{
    gpio_set_level(PIN_LORA_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(PIN_LORA_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    if (!sx_wait_busy())
        return false;
    uint8_t tx[2] = { C_GET_STATUS, 0 }, rx[2] = { 0, 0 };
    if (!sx_xfer(tx, rx, 2))
        return false;
    return rx[1] != 0x00 && rx[1] != 0xFF;     /* a floating bus reads all ones or zeros */
}

/* Reset the chip, program it for LoRa with the parameters in c and start listening.
 * Returns false if a parameter is out of range or the chip does not answer. */
bool sx_configure(const hal_lora_cfg_t *c)
{
    /* bandwidth in Hz -> SetModulationParams code */
    static const struct { uint32_t hz; uint8_t code; } bw_codes[] = {
        { 7800, 0x00 }, { 10400, 0x08 }, { 15600, 0x01 }, { 20800, 0x09 }, { 31250, 0x02 }, { 41700, 0x0A },
        { 62500, 0x03 }, { 125000, 0x04 }, { 250000, 0x05 }, { 500000, 0x06 } };
    uint8_t bw = 0x04;                         /* unknown bandwidth: 125 kHz */
    for (unsigned i = 0; i < sizeof bw_codes / sizeof bw_codes[0]; i++)
        if (bw_codes[i].hz == c->bw_hz)
            bw = bw_codes[i].code;
    if (c->sf < 5 || c->sf > 12 || c->cr < 5 || c->cr > 8 || c->freq_hz < 150000000u ||
        c->freq_hz > 960000000u)
        return false;
    if (!sx_reset())
        return false;
    sx_cfg = *c;
    SX_CMD(C_SET_STANDBY, 0x00);               /* STDBY_RC */
    SX_CMD(C_DIO3_TCXO, 0x02 /* 1.8 V */, 0x00, 0x01, 0x40 /* 5 ms */);
    SX_CMD(C_CLR_ERRORS, 0x00, 0x00);
    SX_CMD(C_CALIBRATE, 0x7F);                 /* all blocks */
    sx_wait_busy();
    SX_CMD(C_DIO2_RFSW, 0x01);
    SX_CMD(C_SET_REGULATOR, 0x01);             /* DC-DC */
    SX_CMD(C_SET_PKT_TYPE, 0x01);              /* LoRa */

    /* image calibration for the band in use, then the carrier: frequency in steps of xtal / 2^25 */
    uint32_t f = c->freq_hz, frf = (uint32_t)(((uint64_t)f << 25) / SX_XTAL_HZ);
    if (f >= 902000000u)
        SX_CMD(C_CAL_IMAGE, 0xE1, 0xE9);
    else if (f >= 863000000u)
        SX_CMD(C_CAL_IMAGE, 0xD7, 0xDB);
    else if (f >= 779000000u)
        SX_CMD(C_CAL_IMAGE, 0xC1, 0xC5);
    else if (f >= 470000000u)
        SX_CMD(C_CAL_IMAGE, 0x75, 0x81);
    else
        SX_CMD(C_CAL_IMAGE, 0x6B, 0x6F);
    sx_wait_busy();
    SX_CMD(C_SET_FREQ, (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf);

    /* transmitter */
    int p = c->power_dbm;
    if (p > 22)
        p = 22;
    if (p < -9)
        p = -9;
    SX_CMD(C_SET_PA, 0x04, 0x07, 0x00, 0x01);  /* SX1262, up to +22 dBm */
    SX_CMD(C_SET_TX_PARAMS, (uint8_t)p, 0x04); /* 200 us ramp */
    sx_write_reg(REG_OCP, 0x38);               /* over-current protection 140 mA */
    /* datasheet 15.2: better PA clamping */
    sx_write_reg(REG_TX_CLAMP, (uint8_t)(sx_read_reg(REG_TX_CLAMP) | 0x1E));
    SX_CMD(C_SET_BUF_BASE, 0x00, 0x00);        /* TX and RX data both start at buffer offset 0 */

    /* modulation; low data rate optimisation when a symbol lasts 16 ms or more */
    uint32_t tsym_us = (uint32_t)(((uint64_t)1000000 << c->sf) / c->bw_hz);
    SX_CMD(C_SET_MOD, c->sf, bw, (uint8_t)(c->cr - 4), tsym_us >= 16000 ? 1 : 0);
    /* LoRa sync word, SX127x-compatible mapping */
    sx_write_reg(REG_SYNC_WORD_MSB, (uint8_t)((c->sync & 0xF0) | 0x04));
    sx_write_reg(REG_SYNC_WORD_LSB, (uint8_t)(((c->sync & 0x0F) << 4) | 0x04));
    /* datasheet 15.4: standard IQ polarity */
    sx_write_reg(REG_IQ_POLARITY, (uint8_t)(sx_read_reg(REG_IQ_POLARITY) | 0x04));
    /* datasheet 15.1: modulation quality fix, bit 2 cleared only at 500 kHz bandwidth */
    sx_write_reg(REG_TX_MODULATION, (uint8_t)(c->bw_hz == 500000 ? sx_read_reg(REG_TX_MODULATION) & ~0x04
                                                                 : sx_read_reg(REG_TX_MODULATION) | 0x04));
    sx_write_reg(REG_RX_GAIN, 0x96);           /* boosted RX gain */

    /* every interrupt we care about goes to DIO1; DIO2 and DIO3 get none */
    uint16_t m = IRQ_TX_DONE | IRQ_RX_DONE | IRQ_PREAMBLE | IRQ_HDR_VALID | IRQ_HDR_ERR | IRQ_CRC_ERR |
                 IRQ_TIMEOUT;
    SX_CMD(C_SET_DIO_IRQ, (uint8_t)(m >> 8), (uint8_t)m, (uint8_t)(m >> 8), (uint8_t)m, 0, 0, 0, 0);
    sx_listen();
    return true;
}
