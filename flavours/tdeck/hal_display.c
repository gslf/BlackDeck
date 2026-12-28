/* BlackDeck - T-Deck Plus HAL: display.
 *
 * ST7789 panel, 320x240 in landscape, on the shared SPI2 bus (write only, 40 MHz) and the
 * pulse-coded backlight driver. The core keeps a full RGB565 framebuffer and hands over the
 * rectangle that changed; this file streams it to the panel. */
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/board.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* BD_QEMU: build for Espressif's QEMU (tools/qemu/run.py). The emulator has no SPI2,
 * SAR ADC or keyboard, so bus transfers are skipped and keys come from UART0.
 * Everything above the bus (RTOS, heap, flash, NVS, FAT, all the apps) is real. */
#ifdef BD_QEMU
/* Stand-in for spi_device_polling_transmit(): pretend the transfer went through. */
static inline esp_err_t qemu_spi_skip(spi_device_handle_t d, spi_transaction_t *t)
{
    (void)d;
    (void)t;
    return ESP_OK;
}
#define spi_device_polling_transmit qemu_spi_skip
#endif

/* ST7789 commands used here */
enum {
    ST_SWRESET = 0x01,                       /* software reset */
    ST_SLPIN = 0x10,                         /* enter sleep mode */
    ST_SLPOUT = 0x11,                        /* leave sleep mode */
    ST_NORON = 0x13,                         /* normal display mode */
    ST_INVOFF = 0x20,                        /* colour inversion off */
    ST_INVON = 0x21,                         /* colour inversion on */
    ST_DISPOFF = 0x28,                       /* display off */
    ST_DISPON = 0x29,                        /* display on */
    ST_CASET = 0x2A,                         /* column address window: start, end (big-endian) */
    ST_RASET = 0x2B,                         /* row address window: start, end (big-endian) */
    ST_RAMWR = 0x2C,                         /* pixel data follows */
    ST_MADCTL = 0x36,                        /* memory access control: scan direction, colour order */
    ST_COLMOD = 0x3A                         /* pixel format */
};

/* MADCTL bits */
enum { MADCTL_MY = 0x80, MADCTL_MX = 0x40, MADCTL_MV = 0x20, MADCTL_BGR = 0x08 };

#define COLMOD_RGB565 0x55                   /* 16 bits per pixel */
#define BL_STEPS 16                          /* brightness levels of the backlight driver */

static spi_device_handle_t lcd_spi;          /* NULL if the display could not be attached */
static uint8_t *lcd_tx_buf;                  /* DMA-capable staging buffer, LCD_CHUNK bytes */
static bool lcd_asleep;                      /* panel is in sleep mode: blits are dropped */
static int lcd_inverted = -1, lcd_bgr = -1;  /* last hal_lcd_config() values, -1 = none yet */
int board_lcd_rot180 = -1;

/* Send one command byte followed by len parameter bytes (len may be 0). */
static void lcd_cmd(uint8_t cmd, const uint8_t *data, int len)
{
    spi_transaction_t t = { .length = 8, .tx_buffer = &cmd };
    gpio_set_level(PIN_LCD_DC, 0);
    spi_device_polling_transmit(lcd_spi, &t);
    if (len > 0) {
        spi_transaction_t d = { .length = (size_t)len * 8, .tx_buffer = data };
        gpio_set_level(PIN_LCD_DC, 1);
        spi_device_polling_transmit(lcd_spi, &d);
    }
}

/* Copy the rectangle x,y w*h of the framebuffer fb (LCD_W pixels per row, RGB565) to the
 * panel. Rectangles that are empty or not fully on screen are ignored. */
void hal_lcd_blit(int x, int y, int w, int h, const uint16_t *fb)
{
    if (!lcd_spi || !lcd_tx_buf || lcd_asleep || w <= 0 || h <= 0)
        return;
    if (x < 0 || y < 0 || x + w > LCD_W || y + h > LCD_H)
        return;
    uint8_t cols[4] = { (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)((x + w - 1) >> 8), (uint8_t)(x + w - 1) };
    uint8_t rows[4] = { (uint8_t)(y >> 8), (uint8_t)y, (uint8_t)((y + h - 1) >> 8), (uint8_t)(y + h - 1) };
    spi_device_acquire_bus(lcd_spi, portMAX_DELAY);
    lcd_cmd(ST_CASET, cols, 4);
    lcd_cmd(ST_RASET, rows, 4);
    lcd_cmd(ST_RAMWR, NULL, 0);
    gpio_set_level(PIN_LCD_DC, 1);
    int n = 0;                                /* bytes waiting in lcd_tx_buf */
    for (int r = 0; r < h; r++) {
        const uint16_t *s = fb + (y + r) * LCD_W + x;
        for (int i = 0; i < w; i++) {         /* panel wants big-endian RGB565 */
            lcd_tx_buf[n++] = (uint8_t)(s[i] >> 8);
            lcd_tx_buf[n++] = (uint8_t)s[i];
            if (n == LCD_CHUNK) {
                spi_transaction_t t = { .length = (size_t)n * 8, .tx_buffer = lcd_tx_buf };
                spi_device_polling_transmit(lcd_spi, &t);
                n = 0;
            }
        }
    }
    if (n) {
        spi_transaction_t t = { .length = (size_t)n * 8, .tx_buffer = lcd_tx_buf };
        spi_device_polling_transmit(lcd_spi, &t);
    }
    spi_device_release_bus(lcd_spi);
}

/* Set the orientation (rot180 = upside down), colour inversion and colour order (bgr) of the
 * panel. Does nothing when the settings are already in effect. */
void hal_lcd_config(bool rot180, bool invert, bool bgr)
{
    if (!lcd_spi || (rot180 == board_lcd_rot180 && invert == lcd_inverted && bgr == lcd_bgr))
        return;
    /* landscape: MV + MX (normal) or MV + MY (upside down); bit 3 = BGR */
    uint8_t mad = (uint8_t)((rot180 ? MADCTL_MY | MADCTL_MV : MADCTL_MX | MADCTL_MV) |
                            (bgr ? MADCTL_BGR : 0));
    lcd_cmd(ST_MADCTL, &mad, 1);
    lcd_cmd(invert ? ST_INVOFF : ST_INVON, NULL, 0);     /* the IPS panel is "inverted" by default */
    board_lcd_rot180 = rot180;
    lcd_inverted = invert;
    lcd_bgr = bgr;
}

/* Put the panel into (sleep = true) or take it out of its low-power sleep mode. */
void hal_lcd_sleep(bool sleep)
{
    if (!lcd_spi || sleep == lcd_asleep)
        return;
    if (sleep) {
        lcd_cmd(ST_DISPOFF, NULL, 0);
        lcd_cmd(ST_SLPIN, NULL, 0);
        lcd_asleep = true;
    } else {
        lcd_cmd(ST_SLPOUT, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(120));       /* the controller needs 120 ms to wake up */
        lcd_cmd(ST_DISPON, NULL, 0);
        lcd_asleep = false;
    }
}

/* Set the backlight brightness, level 0 (off) .. 16 (full).
 * The T-Deck backlight driver takes pulses: 16 brightness steps, each falling
 * edge moves one step down (wrapping), >3 ms low switches it off. */
void hal_backlight(int level)
{
    static int level_now;                     /* what the driver is at, 0 = off */
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    level = CLAMP(level, 0, BL_STEPS);
    if (level == level_now)
        return;
    if (level == 0) {
        gpio_set_level(PIN_LCD_BL, 0);
        vTaskDelay(pdMS_TO_TICKS(4));
        level_now = 0;
        return;
    }
    if (level_now == 0) {                     /* switching on always starts at full brightness */
        gpio_set_level(PIN_LCD_BL, 1);
        level_now = BL_STEPS;
        esp_rom_delay_us(50);
    }
    int pulses = (BL_STEPS + level_now - level) % BL_STEPS;
    portENTER_CRITICAL(&mux);                 /* a stretched low pulse would switch the light off */
    for (int i = 0; i < pulses; i++) {
        gpio_set_level(PIN_LCD_BL, 0);
        esp_rom_delay_us(2);
        gpio_set_level(PIN_LCD_BL, 1);
        esp_rom_delay_us(2);
    }
    portEXIT_CRITICAL(&mux);
    level_now = level;
}

/* Attach the panel to the SPI bus, reset and configure it and show a black frame. The
 * backlight stays off: the core switches it on once there is something to see. */
void board_lcd_init(void)
{
    spi_device_interface_config_t dc = { .clock_speed_hz = 40 * 1000 * 1000, .mode = 0,
                                         .spics_io_num = PIN_LCD_CS, .queue_size = 1,
                                         .flags = SPI_DEVICE_NO_DUMMY };
    if (spi_bus_add_device(SPI2_HOST, &dc, &lcd_spi) != ESP_OK) {
        lcd_spi = NULL;
        return;
    }
    lcd_tx_buf = heap_caps_malloc(LCD_CHUNK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lcd_cmd(ST_SWRESET, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    lcd_cmd(ST_SLPOUT, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(120));
    uint8_t fmt = COLMOD_RGB565;
    lcd_cmd(ST_COLMOD, &fmt, 1);
    hal_lcd_config(false, false, false);
    lcd_cmd(ST_NORON, NULL, 0);
    /* black frame before the panel and the backlight come on */
    if (lcd_tx_buf) {
        uint8_t cols[4] = { 0, 0, (LCD_W - 1) >> 8, (LCD_W - 1) & 0xFF };
        uint8_t rows[4] = { 0, 0, 0, LCD_H - 1 };
        memset(lcd_tx_buf, 0, LCD_CHUNK);
        lcd_cmd(ST_CASET, cols, 4);
        lcd_cmd(ST_RASET, rows, 4);
        lcd_cmd(ST_RAMWR, NULL, 0);
        gpio_set_level(PIN_LCD_DC, 1);
        for (int left = LCD_W * LCD_H * 2; left > 0; left -= LCD_CHUNK) {      /* 2 bytes per pixel */
            spi_transaction_t t = { .length = (size_t)MIN(left, LCD_CHUNK) * 8, .tx_buffer = lcd_tx_buf };
            spi_device_polling_transmit(lcd_spi, &t);
        }
    }
    lcd_cmd(ST_DISPON, NULL, 0);
}
