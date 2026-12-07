/* BlackDeck - T-Deck Plus HAL: system services.
 *
 * Time base, delays, restart, CPU clock, the low-power nap used while the screen is off, the
 * system information text, hardware entropy, the device MAC address, and hal_setup(), which
 * powers the board up and starts every peripheral driver of this folder in a fixed order.
 * Also the ESP-IDF entry point app_main(). */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/board.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#endif
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* CPU frequency last set with hal_cpu_mhz(); 0 until the first call. */
static int cpu_mhz;

/* ------------------------------------------------------------------ time */

/* Milliseconds since boot (wraps around after about 49 days). */
uint32_t hal_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Block the calling task for ms milliseconds; other tasks keep running. */
void hal_sleep(int ms)
{
    if (ms > 0)
        vTaskDelay(pdMS_TO_TICKS(ms));
}

/* Reboot the device. */
void hal_restart(void)
{
#ifdef BD_QEMU
    printf("\n#RESTART requested\n");        /* the test driver treats a real reset as a crash */
    return;
#endif
    esp_restart();
}

/* Run the CPU at a fixed frequency of mhz MHz (no automatic scaling, no automatic light sleep). */
void hal_cpu_mhz(int mhz)
{
    if (mhz == cpu_mhz)
        return;
    esp_pm_config_t pm = { .max_freq_mhz = mhz, .min_freq_mhz = mhz, .light_sleep_enable = false };
    if (esp_pm_configure(&pm) == ESP_OK)
        cpu_mhz = mhz;
}

/* Levels of the four trackball direction pins packed into one value (bit 0 = up, 1 = down,
 * 2 = left, 3 = right). */
static int ball_pin_levels(void)
{
    return gpio_get_level(PIN_TB_UP) | gpio_get_level(PIN_TB_DOWN) << 1 | gpio_get_level(PIN_TB_LEFT) << 2 |
           gpio_get_level(PIN_TB_RIGHT) << 3;
}

/* Low-power wait of up to ms milliseconds, used while the screen is off. Enters light sleep
 * when nothing needs the clocks and returns early when the trackball is clicked or rolled;
 * otherwise it is a plain hal_sleep(). */
void hal_nap(int ms)
{
    static const int ball_pins[4] = { PIN_TB_UP, PIN_TB_DOWN, PIN_TB_LEFT, PIN_TB_RIGHT };
    /* Real light sleep only when nothing needs the clocks: radios, GPS and sound off.
     * Never while a USB host is attached: light sleep drops the USB port on the S3,
     * which would break the serial monitor and the next flash. */
    bool awake = hal_net_busy() || hal_lora_active() || board_gps_on() || board_audio_busy();
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    awake = awake || usb_serial_jtag_is_connected();
#endif
    awake = awake || hal_usb_msc_active();    /* the shared USB drive needs the port alive as well */
#ifdef BD_QEMU
    awake = true;
#endif
    if (awake || gpio_get_level(PIN_TB_CLICK) == 0) {
        hal_sleep(ms);
        return;
    }
    int before = ball_pin_levels();

    /* wake at once on a click or a roll (level-triggered: arm the opposite of what each pin reads now) */
    for (int i = 0; i < 4; i++)
        gpio_intr_disable(ball_pins[i]);     /* a level interrupt would storm the edge counter */
    gpio_wakeup_enable(PIN_TB_CLICK, GPIO_INTR_LOW_LEVEL);
    for (int i = 0; i < 4; i++)
        gpio_wakeup_enable(ball_pins[i], (before >> i & 1) ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000);
    esp_light_sleep_start();

    /* back to normal operation: no wake-up sources, edge interrupts on the direction pins again */
    gpio_wakeup_disable(PIN_TB_CLICK);
    gpio_set_intr_type(PIN_TB_CLICK, GPIO_INTR_DISABLE);
    gpio_sleep_sel_dis(PIN_TB_CLICK);
    for (int i = 0; i < 4; i++) {
        gpio_wakeup_disable(ball_pins[i]);
        gpio_set_intr_type(ball_pins[i], GPIO_INTR_ANYEDGE);
        gpio_sleep_sel_dis(ball_pins[i]);
        gpio_intr_enable(ball_pins[i]);
    }
    int after = ball_pin_levels();
    if (before != after) {                    /* the ball moved while the edge interrupts slept */
        portENTER_CRITICAL(&board_ball_mux);
        board_ball_dx += 8;                   /* report it as movement, enough to wake the screen */
        portEXIT_CRITICAL(&board_ball_mux);
    }
}

/* Write a multi-line ('\n' separated) description of the hardware into buf (n bytes). */
void hal_sysinfo(char *buf, int n)
{
    esp_chip_info_t ci;
    uint32_t flash = 0;                       /* flash chip size in bytes */
    uint8_t mac[6] = { 0 };
    esp_chip_info(&ci);
    esp_flash_get_size(NULL, &flash);
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(buf, n,
             "Board: LilyGO T-Deck Plus\nCPU: ESP32-S3 rev %d.%d, %d cores, %d MHz\nFlash: %u MB\n"
             "Heap free: %u KB\nPSRAM free: %u KB\nIDF %s\nMAC %02X:%02X:%02X:%02X:%02X:%02X",
             ci.revision / 100, ci.revision % 100, ci.cores, cpu_mhz, (unsigned)(flash >> 20),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), esp_get_idf_version(),
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* Fill buf with n bytes from the hardware random number generator. */
void hal_entropy(uint8_t *buf, size_t n)
{
    esp_fill_random(buf, n);
}

/* Factory MAC address of the device (the WiFi station address), all zeros if it cannot be read. */
void hal_dev_mac(uint8_t mac[6])
{
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK)
        memset(mac, 0, 6);
}

/* ------------------------------------------------------------------ init */

/* Power the board up and start all peripheral drivers. Called once, first thing, by bd_main().
 * The order matters: power rail and chip-selects, NVS, the SPI bus, then the devices on it. */
void hal_setup(void)
{
    /* peripheral power rail first, and every chip-select on the shared bus high */
    gpio_config_t out = { .pin_bit_mask = 1ULL << PIN_POWERON | 1ULL << PIN_LCD_CS | 1ULL << PIN_SD_CS |
                                          1ULL << PIN_LORA_CS | 1ULL << PIN_LCD_DC | 1ULL << PIN_LCD_BL,
                          .mode = GPIO_MODE_OUTPUT };
    static const int hold_pins[] = { PIN_POWERON, PIN_LCD_CS, PIN_SD_CS, PIN_LORA_CS, PIN_LCD_DC,
                                     PIN_LCD_BL };
    /* levels first, so no chip-select glitches low when the outputs switch on */
    gpio_set_level(PIN_LCD_BL, 0);
    gpio_set_level(PIN_LCD_CS, 1);
    gpio_set_level(PIN_SD_CS, 1);
    gpio_set_level(PIN_LORA_CS, 1);
    gpio_set_level(PIN_POWERON, 1);
    gpio_config(&out);
    gpio_set_level(PIN_LCD_BL, 0);
    gpio_set_level(PIN_LCD_CS, 1);
    gpio_set_level(PIN_SD_CS, 1);
    gpio_set_level(PIN_LORA_CS, 1);
    gpio_set_level(PIN_POWERON, 1);
    /* IDF floats every GPIO during light sleep unless told otherwise: the power
     * rail and the chip-selects must hold their level while the screen naps. */
    for (int i = 0; i < ARRAY_N(hold_pins); i++)
        gpio_sleep_sel_dis(hold_pins[i]);
    vTaskDelay(pdMS_TO_TICKS(50));            /* let the rail settle before talking to anything */

    board_nvs_init();

    spi_bus_config_t bus = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCK,
                             .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_CHUNK };
    spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    gpio_set_pull_mode(PIN_MISO, GPIO_PULLUP_ONLY);
    board_lcd_init();
    board_input_init();
    board_power_init();
    board_audio_init();

    board_flash_mount();
    hal_sd_mount();
}

/* ESP-IDF entry point: hand over to the portable firmware, which never returns. */
void app_main(void)
{
    bd_main();
}
