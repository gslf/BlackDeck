/* BlackDeck - SX1262 LoRa chip driver: internal header shared by sx1262.c and hal_lora.c.
 *
 * sx1262.c talks to the chip (SPI commands, reset, configuration); hal_lora.c owns the task
 * that runs the radio and implements the hal_lora_* API on top of the functions declared here.
 * All of them must be called from one task at a time: in practice the radio task. */
#ifndef BD_HAL_ESP_SX1262_H
#define BD_HAL_ESP_SX1262_H
#include <stdbool.h>
#include <stdint.h>
#include "hal/hal.h"
#include "driver/spi_master.h"

/* SX126x command opcodes (datasheet chapter 13) */
enum {
    C_SET_SLEEP = 0x84, C_SET_STANDBY = 0x80, C_SET_TX = 0x83, C_SET_RX = 0x82, C_SET_REGULATOR = 0x96,
    C_CALIBRATE = 0x89, C_CAL_IMAGE = 0x98, C_SET_PA = 0x95, C_WRITE_REG = 0x0D, C_READ_REG = 0x1D,
    C_WRITE_BUF = 0x0E, C_READ_BUF = 0x1E, C_SET_DIO_IRQ = 0x08, C_GET_IRQ = 0x12, C_CLR_IRQ = 0x02,
    C_DIO2_RFSW = 0x9D, C_DIO3_TCXO = 0x97, C_SET_FREQ = 0x86, C_SET_PKT_TYPE = 0x8A, C_SET_TX_PARAMS = 0x8E,
    C_SET_MOD = 0x8B, C_SET_PKT = 0x8C, C_SET_BUF_BASE = 0x8F, C_GET_STATUS = 0xC0, C_GET_RX_BUF = 0x13,
    C_GET_PKT_STATUS = 0x14, C_CLR_ERRORS = 0x07
};

/* Interrupt flags (GetIrqStatus / ClearIrqStatus / SetDioIrqParams) */
enum {
    IRQ_TX_DONE = 1,                         /* packet sent */
    IRQ_RX_DONE = 2,                         /* packet received */
    IRQ_PREAMBLE = 4,                        /* preamble detected: a packet is arriving */
    IRQ_HDR_VALID = 0x10,                    /* LoRa header received */
    IRQ_HDR_ERR = 0x20,                      /* LoRa header CRC error */
    IRQ_CRC_ERR = 0x40,                      /* payload CRC error */
    IRQ_TIMEOUT = 0x200                      /* RX or TX timeout */
};

#define SX_MAX_PACKET 255                    /* longest LoRa payload in bytes */

extern spi_device_handle_t sx_dev;    /* the chip on SPI2; NULL until hal_lora.c attaches it */
extern hal_lora_cfg_t sx_cfg;         /* configuration given to the last sx_configure() that got past reset */

bool sx_wait_busy(void);
bool sx_xfer(const uint8_t *tx, uint8_t *rx, int n);
bool sx_cmd(uint8_t op, const uint8_t *arg, int n);
bool sx_query(uint8_t op, uint8_t *out, int n);
uint16_t sx_get_irq(void);
void sx_set_packet(int len);
void sx_listen(void);
bool sx_reset(void);
bool sx_configure(const hal_lora_cfg_t *c);

/* Send command op with the listed argument bytes: SX_CMD(C_SET_STANDBY, 0x00); */
#define SX_CMD(op, ...) \
    do { \
        const uint8_t args_[] = { __VA_ARGS__ }; \
        sx_cmd(op, args_, (int)sizeof args_); \
    } while (0)

#endif
