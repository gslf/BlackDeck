/* BlackDeck - T-Deck Plus HAL: storage.
 *
 * Three stores:
 *   /sd   the SD card, FAT, on the shared SPI2 bus; may be missing or pulled at any time
 *   /int  a wear-levelled FAT partition ("storage") in the internal flash
 *   NVS   the settings blob of the core (namespace "bd", key "cfg")
 * The virtual paths the core uses are the real VFS paths here, so hal_fs_real() only checks them.
 *
 * While the card is shared with a computer as a USB drive (usb_drive.c) it is lent out with
 * board_sd_lend(): /sd is unmounted and stays "not there" until board_sd_return(). */
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/board.h"

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_vfs_fat.h"
#include "hal/esp/storage.h"
#include "sdmmc_cmd.h"

#define SD_CHECK_MS 2000                     /* how often hal_sd_ok() asks the card if it is still there */

static sdmmc_card_t *sd_card;                /* NULL while no card is mounted */
static bool sd_ok;
static sdmmc_card_t *lent_card;              /* the card while usb_drive.c has it (no FAT mounted), else NULL */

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
