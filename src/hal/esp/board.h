/* BlackDeck - T-Deck Plus board support: internal header of the ESP32 HAL (src/hal/esp).
 *
 * Holds the pin map of the LilyGO T-Deck / T-Deck Plus and the few symbols the HAL source files
 * share with each other. Nothing outside src/hal/esp includes this file: the rest of the firmware
 * only sees hal/hal.h.
 *
 * How the HAL is split:
 *   hal_system.c   time, delays, restart, CPU clock, light-sleep nap, system info, entropy, hal_setup()
 *   hal_display.c  ST7789 panel on SPI2 and the backlight driver
 *   hal_input.c    trackball (GPIO), keyboard and GT911 touch panel (both on I2C0)
 *   hal_power.c    battery voltage (ADC) and USB power detection
 *   hal_audio.c    beeps on the I2S amplifier
 *   hal_storage.c  SD card, internal FAT partition, NVS settings blob
 *   hal_usb.c      the SD card as a USB mass-storage drive (TinyUSB on the USB-OTG controller)
 *   hal_gps.c      GPS receiver on UART1
 *   hal_qemu.c     test console of the emulator build (BD_QEMU only)
 *   sx1262.c       SX1262 LoRa chip: SPI commands and configuration
 *   hal_lora.c     LoRa radio task and the hal_lora_* API
 *   hal_net.c      WiFi, NTP and Bluetooth LE
 *
 * Bus sharing: the display, the SD card and the SX1262 radio sit on SPI2 (the ESP-IDF bus lock
 * arbitrates between them); the keyboard MCU and the touch controller share I2C0. */
#ifndef BD_HAL_ESP_BOARD_H
#define BD_HAL_ESP_BOARD_H
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "sd_protocol_types.h"

/* ---------------------------------------------------------------- pin map (GPIO numbers) */
#define PIN_POWERON 10                       /* peripheral power rail enable, active high */

/* SPI2: display, SD card, LoRa radio */
#define PIN_SCK 40
#define PIN_MOSI 41
#define PIN_MISO 38
#define PIN_LCD_CS 12
#define PIN_LCD_DC 11                        /* display data (1) / command (0) select */
#define PIN_LCD_BL 42                        /* backlight driver, pulse-coded brightness */
#define PIN_SD_CS 39
#define PIN_LORA_CS 9                        /* SX1262 NSS */
#define PIN_LORA_RST 17                      /* SX1262 reset, active low */
#define PIN_LORA_BUSY 13                     /* SX1262 BUSY: high while the chip cannot take a command */
#define PIN_LORA_DIO1 45                     /* SX1262 interrupt line */

/* I2C0: keyboard MCU and GT911 touch controller */
#define PIN_SDA 18
#define PIN_SCL 8
#define PIN_TOUCH_INT 16

/* trackball: four hall sensors that toggle while the ball rolls, plus the click switch (active low) */
#define PIN_TB_UP 3
#define PIN_TB_DOWN 15
#define PIN_TB_LEFT 1
#define PIN_TB_RIGHT 2
#define PIN_TB_CLICK 0

#define PIN_BAT_ADC 4                        /* ADC1 channel 3, 1:2 divider */

/* I2S speaker amplifier */
#define PIN_I2S_BCK 7
#define PIN_I2S_WS 5
#define PIN_I2S_DOUT 6

/* GPS receiver (T-Deck Plus only) */
#define PIN_GPS_TX 43                        /* MCU -> GPS */
#define PIN_GPS_RX 44

/* Largest SPI transfer on the shared bus, in bytes: the display sends pixels in chunks of this size. */
#define LCD_CHUNK 16384

/* ------------------------------------------------- start-up hooks, called once by hal_setup() */
void board_nvs_init(void);                   /* hal_storage.c: NVS flash partition */
void board_lcd_init(void);                   /* hal_display.c: panel on, black frame */
void board_input_init(void);                 /* hal_input.c: trackball pins, I2C bus, keyboard, touch */
void board_power_init(void);                 /* hal_power.c: battery ADC */
void board_audio_init(void);                 /* hal_audio.c: I2S channel and tone task */
void board_flash_mount(void);                /* hal_storage.c: internal FAT partition at /int */

/* ------------------------------------------------------------------- shared driver state */
/* Display orientation as last set by hal_lcd_config(): 1 = rotated 180 degrees, 0 = normal,
 * -1 = not configured yet. The trackball and the touch panel flip their axes to match. */
extern int board_lcd_rot180;

/* Trackball steps counted by the edge interrupts since the last hal_ball_read(); read and
 * written only inside board_ball_mux (the emulator's test console is the one exception). */
extern volatile int board_ball_dx, board_ball_dy;
extern portMUX_TYPE board_ball_mux;

/* What keeps hal_nap() from entering light sleep, because it needs the clocks running: */
bool board_gps_on(void);                     /* hal_gps.c: the receiver is switched on */
bool board_audio_busy(void);                 /* hal_audio.c: a tone is playing or queued (or no audio) */
bool hal_lora_active(void);                  /* hal_lora.c: the radio is listening */
bool hal_net_busy(void);                     /* hal_net.c: WiFi or Bluetooth is on */

/* ------------------------------------------------------------------------- USB drive */
/* How hal_usb_msc_stop() gives the single USB port back to the serial console (USB-Serial-JTAG):
 * 0 = at run time (TinyUSB is uninstalled and the PHY switched back; a restart is only the
 *     fallback when that fails), 1 = always by restarting the device. */
#define USB_MSC_STOP_RESTART 0

/* hal_storage.c: the SD card as a bare block device for the USB drive */
sdmmc_card_t *board_sd_lend(void);           /* unmount /sd and hand the card out; NULL if there is none */
void board_sd_return(void);                  /* take it back and mount /sd again */

/* hal_usb.c: a computer is talking to the shared drive (the serial console cannot see it then) */
bool board_usb_msc_host(void);

#ifdef BD_QEMU
/* hal_qemu.c: keys and trackball come from the UART0 test console instead of the real devices */
int  qemu_kbd_read(void);
bool qemu_ball_pressed(void);
#endif

#endif
