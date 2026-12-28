#include "tab5.h"
#include "hal/hal.h"
#include "hal/esp/storage.h"
#include "hal/esp/usb_drive.h"
#include "hal/esp/radio.h"
#include "bsp/esp-bsp.h"
#include "driver/usb_serial_jtag.h"
#include "esp_hosted.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

static sdmmc_card_t *card;
static i2c_master_dev_handle_t gauge;

void hal_setup(void)
{
    board_nvs_init();
    ESP_ERROR_CHECK(bsp_i2c_init());
    tab5_display_init();
    tab5_keyboard_init();
    tab5_audio_init();
    i2c_device_config_t ina226 = { .device_address = 0x41, .scl_speed_hz = 100000 };
    i2c_master_bus_add_device(bsp_i2c_get_handle(), &ina226, &gauge);
    board_flash_mount();
    hal_sd_mount();
}

void hal_sysinfo(char *buf, int n)
{
    snprintf(buf, n, "Board: " BD_MODEL "\nCPU: ESP32-P4, %d MHz\nPSRAM free: %u KB\nIDF %s",
             CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024,
             esp_get_idf_version());
}

void hal_nap(int ms) { hal_sleep(ms); }
void hal_cpu_mhz(int mhz) {}                 /* fixed P4 clock */
bool hal_usb_power(void) { return hal_usb_msc_active() ? board_usb_msc_host() : usb_serial_jtag_is_connected(); }

int hal_batt_mv(void)
{
    uint8_t reg = 2, data[2];                 /* INA226 bus voltage, 1.25 mV per count */
    if (!gauge || i2c_master_transmit_receive(gauge, &reg, 1, data, 2, 20) != ESP_OK)
        return 0;
    int mv = (data[0] * 256 + data[1]) * 5 / 4;
    return mv <= 8800 ? mv / 2 : 0;           /* two cells, core expects voltage per cell */
}

bool board_radio_ready(void)
{
    static bool connected;
    if (!connected) {
        esp_io_expander_handle_t io = bsp_io_expander_init();
        if (!io || esp_io_expander_set_dir(io, IO_EXPANDER_PIN_NUM_0, IO_EXPANDER_OUTPUT) != ESP_OK ||
            esp_io_expander_set_level(io, IO_EXPANDER_PIN_NUM_0, 0) != ESP_OK || /* internal antenna */
            esp_io_expander_set_output_mode(io, IO_EXPANDER_PIN_NUM_0, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL) != ESP_OK ||
            bsp_feature_enable(BSP_FEATURE_WIFI, true) != ESP_OK)
            return false;
        connected = esp_hosted_init() == ESP_OK && esp_hosted_connect_to_slave() == ESP_OK;
    }
    return connected;
}

/* Slot 0 is the card, slot 1 is reserved for the C6. Keep the LDO across
 * remounts, including retries after boot without a card. */
static sd_pwr_ctrl_handle_t power;
static sdmmc_card_t raw;
static bool lent;

static void sd_config(sdmmc_host_t *host, sdmmc_slot_config_t *slot)
{
    bsp_sdcard_get_sdmmc_host(SDMMC_HOST_SLOT_0, host);
    bsp_sdcard_sdmmc_get_slot(SDMMC_HOST_SLOT_0, slot);
    host->pwr_ctrl_handle = power;
}

bool hal_sd_mount(void)
{
    if (lent)
        return false;
    if (card) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT, card);
        card = NULL;
    }
    sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = 4 };
    if (!power && sd_pwr_ctrl_new_on_chip_ldo(&ldo, &power) != ESP_OK)
        return false;
    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    sd_config(&host, &slot);
    esp_vfs_fat_mount_config_t mount = { .max_files = 6, .format_if_mount_failed = false };
    if (esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mount, &card) != ESP_OK)
        card = NULL;
    return card != NULL;
}

bool hal_sd_ok(void)
{
    static uint32_t last;
    if (card && hal_ms() - last > 2000) {
        last = hal_ms();
        if (sdmmc_get_status(card) != ESP_OK) {
            esp_vfs_fat_sdcard_unmount(SD_MOUNT, card);
            card = NULL;
        }
    }
    return card != NULL;
}

sdmmc_card_t *board_sd_lend(void)
{
    if (!hal_sd_ok() || esp_vfs_fat_sdcard_unmount(SD_MOUNT, card) != ESP_OK)
        return NULL;
    card = NULL;
    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    sd_config(&host, &slot);
    if (host.init() == ESP_OK && sdmmc_host_init_slot(host.slot, &slot) == ESP_OK) {
        if (sdmmc_card_init(&host, &raw) == ESP_OK) {
            lent = true;
            return &raw;
        }
        sdmmc_host_deinit_slot(host.slot);
    }
    hal_sd_mount();
    return NULL;
}

void board_sd_return(void)
{
    if (lent) {
        sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
        lent = false;
        hal_sd_mount();
    }
}
