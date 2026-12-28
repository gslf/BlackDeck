#include "core/bd.h"
/* Shared TinyUSB mass storage. The board releases its FAT mount and
 * lends a raw SPI or SDMMC card for the duration of a USB session. */

#include "hal/hal.h"
#include "hal/esp/usb_drive.h"

#if defined(BD_QEMU) || !CONFIG_TINYUSB_MSC_ENABLED

/* No USB drive in this build (the emulator has no USB-OTG controller). */
bool hal_usb_msc_start(void) { return false; }
void hal_usb_msc_stop(void) {}
bool hal_usb_msc_active(void) { return false; }
bool hal_usb_msc_ejected(void) { return false; }
bool board_usb_msc_host(void) { return false; }

#else

#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "hal/usb_wrap_ll.h"
#else
#include "soc/rtc_cntl_struct.h"
#endif
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"

#define USB_APP_MOUNT    "/usbsd"            /* where esp_tinyusb mounts the card for us after an eject */
#define USB_APP_FILES    2                   /* open files allowed on that mount (we never use it) */
#define USB_GONE_MS      2000                /* a bus quiet for this long counts as "computer gone" */
#define USB_QUIESCE_MS   300                 /* after leaving the bus: time for a card transfer in flight */
#define USB_DELETE_TRIES 40                  /* retries (USB_DELETE_WAIT_MS apart) while writes are queued */
#define USB_DELETE_WAIT_MS 50

static tinyusb_msc_storage_handle_t storage; /* the card as seen by TinyUSB */
static bool active;                          /* between a successful start and stop */

/* Written by the TinyUSB task (callbacks below), read by the main task. */
static volatile bool host_seen;              /* a computer has configured the drive at least once */
static volatile bool bus_live;               /* configured and not suspended right now */
static volatile bool medium_ejected;         /* the computer sent "eject" and has not taken the drive again */
static volatile uint32_t quiet_since;        /* hal_ms() when the bus went quiet (valid while !bus_live) */

/* TinyUSB device events: the computer configured the drive, went away, or (un)suspended the bus. */
static void usb_event(tinyusb_event_t *event, void *arg)
{
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
    case TINYUSB_EVENT_RESUMED:
        host_seen = true;
        bus_live = true;
        break;
    case TINYUSB_EVENT_DETACHED:
    case TINYUSB_EVENT_SUSPENDED:
        quiet_since = hal_ms();
        bus_live = false;
        break;
    }
}

/* Storage events of the mass-storage class. esp_tinyusb answers the SCSI "eject" command
 * (START STOP UNIT with LoEj) by taking the medium away from the computer and mounting it
 * for the application, and takes it back to USB when the computer configures the device
 * again. MOUNT_START still reports the previous owner. Wait for the final
 * event before allowing the UI to tear down storage. */
static void storage_event(tinyusb_msc_storage_handle_t handle, tinyusb_msc_event_t *event, void *arg)
{
    medium_ejected = event->id != TINYUSB_MSC_EVENT_MOUNT_START &&
                     event->mount_point == TINYUSB_MSC_STORAGE_MOUNT_APP;
}

/* Restore the boot-time serial port after the OTG driver has stopped. */
static void phy_to_serial_jtag(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
#else
    RTCCNTL.usb_conf.sw_usb_phy_sel = 0;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 0;
#endif
}

/* Remove the drive and TinyUSB. Returns false if something could not be freed in an orderly
 * way; the caller then restarts the device. */
static bool usb_teardown(void)
{
    esp_err_t e = ESP_FAIL;
    tud_disconnect();                        /* D+ pull-up off: the computer sees the drive unplugged */
    vTaskDelay(pdMS_TO_TICKS(USB_QUIESCE_MS));
    /* the storage cannot be deleted while writes accepted from the computer are still queued */
    for (int i = 0; i < USB_DELETE_TRIES; i++) {
        e = tinyusb_msc_delete_storage(storage);
        if (e != ESP_ERR_INVALID_STATE)
            break;
        vTaskDelay(pdMS_TO_TICKS(USB_DELETE_WAIT_MS));
    }
    if (e != ESP_OK)
        return false;
    storage = NULL;
    if (tinyusb_msc_uninstall_driver() != ESP_OK)
        return false;
    return tinyusb_driver_uninstall() == ESP_OK;         /* stops the TinyUSB task, frees the PHY */
}

/* Unmount /sd and show the card to the computer as a USB drive. Returns false if there is no
 * card or USB could not be started (the card is then mounted for the firmware again). */
bool hal_usb_msc_start(void)
{
    if (active)
        return true;
    sdmmc_card_t *card = board_sd_lend();
    if (!card)
        return false;
    host_seen = bus_live = medium_ejected = false;

    const tinyusb_msc_driver_config_t driver_cfg = { .callback = storage_event };
    const tinyusb_msc_storage_config_t storage_cfg = {
        .medium.card = card,
        /* never format a card the firmware cannot read when the computer ejects it */
        .fat_fs = { .base_path = USB_APP_MOUNT, .config.max_files = USB_APP_FILES, .do_not_format = true },
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
    };
    /* default descriptors (strings from sdkconfig), full speed, bus powered, no VBUS sensing */
    tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG(usb_event);
    usb_cfg.port = TINYUSB_PORT_FULL_SPEED_0;

    if (tinyusb_msc_install_driver(&driver_cfg) != ESP_OK)
        goto fail_card;
    if (tinyusb_msc_new_storage_sdmmc(&storage_cfg, &storage) != ESP_OK)
        goto fail_driver;
#if CONFIG_IDF_TARGET_ESP32P4
    /* Tab5 USB-C is on GPIO24/25 (FS PHY 0). The default P4 high-speed
     * controller is wired to USB-A. Switch only for this session. */
    usb_wrap_ll_phy_select(&USB_WRAP, 0);
#endif
    if (tinyusb_driver_install(&usb_cfg) != ESP_OK)      /* takes the PHY from USB-Serial-JTAG */
        goto fail_storage;
    active = true;
    return true;

fail_storage:
    tinyusb_msc_delete_storage(storage);
    storage = NULL;
    phy_to_serial_jtag();
fail_driver:
    tinyusb_msc_uninstall_driver();
fail_card:
    board_sd_return();
    return false;
}

/* Take the card back: remove the drive, return the USB port to the serial console and mount
 * /sd again. Restarts the device instead when TinyUSB could not
 * be removed cleanly; the caller has saved its state. */
void hal_usb_msc_stop(void)
{
    if (!active)
        return;
    bool clean = usb_teardown();
    phy_to_serial_jtag();
    active = false;
    if (!clean)
        esp_restart();
    board_sd_return();
}

/* True while the card is shared. */
bool hal_usb_msc_active(void)
{
    return active;
}

/* True when it is safe to take the card back: the computer ejected the drive, or it had the
 * drive and its bus has been quiet for USB_GONE_MS (cable pulled, drive powered off by "safely
 * remove", or the computer asleep). */
bool hal_usb_msc_ejected(void)
{
    if (!active)
        return false;
    if (medium_ejected)
        return true;
    return host_seen && !bus_live && hal_ms() - quiet_since >= USB_GONE_MS;
}

/* True while a computer is talking to the shared drive: the stand-in for
 * usb_serial_jtag_is_connected(), which sees nothing while the PHY belongs to USB-OTG. */
bool board_usb_msc_host(void)
{
    return active && bus_live;
}

#endif
