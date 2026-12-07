/* BlackDeck - T-Deck Plus HAL: storage.
 *
 * Three stores:
 *   /sd   the SD card, FAT, on the shared SPI2 bus; may be missing or pulled at any time
 *   /int  a wear-levelled FAT partition ("storage") in the internal flash
 *   NVS   the settings blob of the core (namespace "bd", key "cfg")
 * The virtual paths the core uses are the real VFS paths here, so hal_fs_real() only checks them.
 *
 * While the card is shared with a computer as a USB drive (hal_usb.c) it is lent out with
 * board_sd_lend(): /sd is unmounted and stays "not there" until board_sd_return(). */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/board.h"

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"
#include "wear_levelling.h"

#define SD_MOUNT "/sd"
#define INT_MOUNT "/int"
#define NVS_NAMESPACE "bd"
#define NVS_CFG_KEY "cfg"
#define SD_CHECK_MS 2000                     /* how often hal_sd_ok() asks the card if it is still there */

static sdmmc_card_t *sd_card;                /* NULL while no card is mounted */
static wl_handle_t flash_wl = WL_INVALID_HANDLE;         /* wear-levelling handle of /int */
static bool sd_ok, int_ok;                   /* /sd and /int are mounted and usable */
static sdmmc_card_t *lent_card;              /* the card while hal_usb.c has it (no FAT mounted), else NULL */

/* Fill in the SD-over-SPI host and slot descriptions of this board. */
static void sd_bus_config(sdmmc_host_t *host, sdspi_device_config_t *slot)
{
    *host = (sdmmc_host_t)SDSPI_HOST_DEFAULT();
    host->slot = SPI2_HOST;
    *slot = (sdspi_device_config_t)SDSPI_DEVICE_CONFIG_DEFAULT();
    slot->gpio_cs = PIN_SD_CS;
    slot->host_id = SPI2_HOST;
}

/* Mount the SD card, unmounting it first if it was mounted. Returns true if a card is usable.
 * Does nothing (false) while the card is lent to the USB drive. */
bool hal_sd_mount(void)
{
    if (lent_card)
        return false;
    if (sd_card) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT, sd_card);
        sd_card = NULL;
    }
    sd_ok = false;
#ifdef BD_QEMU
    return false;
#endif
    sdmmc_host_t host;
    sdspi_device_config_t slot;
    sd_bus_config(&host, &slot);
    esp_vfs_fat_sdmmc_mount_config_t mc = { .format_if_mount_failed = false, .max_files = 6,
                                            .allocation_unit_size = 0 };
    if (esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mc, &sd_card) != ESP_OK) {
        sd_card = NULL;
        return false;
    }
    sd_ok = true;
    return true;
}

/* True while the SD card is mounted. Checks now and then that the card still answers and
 * unmounts it when it does not. */
bool hal_sd_ok(void)
{
    static uint32_t last_poll;
    if (sd_ok && sd_card && hal_ms() - last_poll > SD_CHECK_MS) {     /* notice a pulled card */
        last_poll = hal_ms();
        if (sdmmc_get_status(sd_card) != ESP_OK) {
            esp_vfs_fat_sdcard_unmount(SD_MOUNT, sd_card);
            sd_card = NULL;
            sd_ok = false;
        }
    }
    return sd_ok;
}

/* True if the internal FAT partition is mounted. */
bool hal_int_ok(void)
{
    return int_ok;
}

/* Translate a virtual path ("/sd/..." or "/int/...") into the path to hand to fopen() etc.
 * buf (n bytes) receives it. Returns buf, or NULL if the path is outside the two stores,
 * contains "..", does not fit, or its store is not mounted. */
const char *hal_fs_real(const char *vpath, char *buf, size_t n)
{
    bool sd = !strncmp(vpath, "/sd", 3) && (vpath[3] == '/' || !vpath[3]);
    bool in = !strncmp(vpath, "/int", 4) && (vpath[4] == '/' || !vpath[4]);
    if ((!sd && !in) || strstr(vpath, "..") || (sd && !sd_ok) || (in && !int_ok))
        return NULL;
    if (strlen(vpath) >= n)
        return NULL;
    strcpy(buf, vpath);
    return buf;
}

/* Size and free space in bytes of the store mounted at mount ("/sd", anything else means
 * "/int"). Returns false if that store is not available. */
bool hal_fs_usage(const char *mount, uint64_t *total, uint64_t *free_)
{
    bool sd = !strcmp(mount, "/sd");
    if ((sd && !hal_sd_ok()) || (!sd && !int_ok))
        return false;
    return esp_vfs_fat_info(sd ? SD_MOUNT : INT_MOUNT, total, free_) == ESP_OK;
}

/* Read the settings blob into buf. Fails (false) unless a blob of exactly n bytes is stored. */
bool hal_cfg_load(void *buf, size_t n)
{
    nvs_handle_t h;
    size_t len = n;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
        return false;
    bool ok = nvs_get_blob(h, NVS_CFG_KEY, buf, &len) == ESP_OK && len == n;
    nvs_close(h);
    return ok;
}

/* Store the n bytes at buf as the settings blob. Returns true when written and committed. */
bool hal_cfg_save(const void *buf, size_t n)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(h, NVS_CFG_KEY, buf, n) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

/* Bring up the NVS partition; it is erased and recreated when full or written by another
 * NVS version. */
void board_nvs_init(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

/* Mount the internal FAT partition at /int, formatting it on first use. */
void board_flash_mount(void)
{
    esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6,
                                      .allocation_unit_size = 4096 };
    int_ok = esp_vfs_fat_spiflash_mount_rw_wl(INT_MOUNT, "storage", &mc, &flash_wl) == ESP_OK;
}

/* ------------------------------------------------- lending the card to the USB drive */

/* Take the card away from the firmware: unmount /sd and initialise the card again without a
 * file system, as a bare block device. Returns the card, or NULL if there is no usable card
 * (in that case /sd is left as it was, if it can be mounted again). */
sdmmc_card_t *board_sd_lend(void)
{
#ifdef BD_QEMU
    return NULL;
#endif
    if (lent_card)
        return lent_card;
    if (!hal_sd_ok())
        return NULL;
    esp_vfs_fat_sdcard_unmount(SD_MOUNT, sd_card);       /* also releases the SPI device and the card */
    sd_card = NULL;
    sd_ok = false;

    sdmmc_host_t host;
    sdspi_device_config_t slot;
    sdspi_dev_handle_t dev;
    sd_bus_config(&host, &slot);
    sdmmc_card_t *card = malloc(sizeof *card);
    if (card && sdspi_host_init_device(&slot, &dev) == ESP_OK) {
        host.slot = dev;                     /* from here on the "slot" is the SPI device handle */
        if (sdmmc_card_init(&host, card) == ESP_OK) {
            lent_card = card;
            return card;
        }
        sdspi_host_remove_device(dev);
    }
    free(card);
    hal_sd_mount();
    return NULL;
}

/* Give the card back after board_sd_lend(): release the bare card and mount /sd again. */
void board_sd_return(void)
{
    if (!lent_card)
        return;
    sdspi_host_remove_device(lent_card->host.slot);
    free(lent_card);
    lent_card = NULL;
    hal_sd_mount();
}
