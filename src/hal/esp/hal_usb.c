/* BlackDeck - T-Deck Plus HAL: the SD card as a USB mass-storage drive.
 *
 * The ESP32-S3 has one USB port and one internal PHY, which serves either the built-in
 * USB-Serial-JTAG controller (serial console, flashing with automatic reset: the normal state)
 * or the USB-OTG controller. While the drive is shared the PHY belongs to USB-OTG, run by
 * TinyUSB through the espressif/esp_tinyusb component (src/idf_component.yml) with its
 * mass-storage class and the SD card as the medium: the computer reads and writes the card's
 * sectors directly, so the firmware must not have its own FAT mounted (hal_storage.c lends the
 * card out). There is no serial console and no automatic reset for flashing during that time.
 *
 * Nothing of TinyUSB runs until hal_usb_msc_start(). hal_usb_msc_stop() removes it again and
 * gives the PHY back to USB-Serial-JTAG; see USB_MSC_STOP_RESTART in board.h.
 *
 * The board cannot sense the USB supply voltage, so "the cable was pulled" looks like "the bus
 * went quiet" (suspend): the same as a computer going to sleep. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/board.h"

#if defined(BD_QEMU) || !CONFIG_TINYUSB_MSC_ENABLED

/* No USB drive in this build (the emulator has no USB-OTG controller). */
bool hal_usb_msc_start(void) { return false; }
void hal_usb_msc_stop(void) {}
bool hal_usb_msc_active(void) { return false; }
bool hal_usb_msc_ejected(void) { return false; }
bool board_usb_msc_host(void) { return false; }

#else

#include "esp_system.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_struct.h"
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
 * again. Every event is part of one of those two moves; only "mount complete, owner USB"
 * means the computer has the medium (again). */
static void storage_event(tinyusb_msc_storage_handle_t handle, tinyusb_msc_event_t *event, void *arg)
{
    bool back_to_usb = event->id == TINYUSB_MSC_EVENT_MOUNT_COMPLETE &&
                       event->mount_point == TINYUSB_MSC_STORAGE_MOUNT_USB;
    medium_ejected = !back_to_usb;
}

/* Route the internal PHY back to the USB-Serial-JTAG controller.
 *
 * tinyusb_driver_install() -> usb_new_phy() switches the PHY multiplexer to USB-OTG with the two
 * bits of RTC_CNTL_USB_CONF_REG written by usb_wrap_ll_phy_enable_external() (ESP-IDF,
 * components/esp_hal_usb/esp32s3/include/hal/usb_wrap_ll.h): SW_HW_USB_PHY_SEL = 1 (software
 * decides) and SW_USB_PHY_SEL = 1 (PHY -> USB-OTG). usb_del_phy() leaves them alone and, being in
 * the RTC domain, they also survive esp_restart(). Clearing both restores the power-on state:
 * the eFuse default decides, which is USB-Serial-JTAG. The controller then pulls D+ up and the
 * computer enumerates the serial port again. */
static void phy_to_serial_jtag(void)
{
    RTCCNTL.usb_conf.sw_usb_phy_sel = 0;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 0;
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
    const tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG(usb_event);

    if (tinyusb_msc_install_driver(&driver_cfg) != ESP_OK)
        goto fail_card;
    if (tinyusb_msc_new_storage_sdmmc(&storage_cfg, &storage) != ESP_OK)
        goto fail_driver;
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
 * /sd again. Restarts the device instead when USB_MSC_STOP_RESTART is set or TinyUSB could not
 * be removed cleanly; the caller has saved its state. */
void hal_usb_msc_stop(void)
{
    if (!active)
        return;
    bool clean = usb_teardown();
    phy_to_serial_jtag();
    active = false;
    if (!clean || USB_MSC_STOP_RESTART)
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
