/* BlackDeck - USB drive: share the SD card with a computer over USB.
 *
 * The HAL can turn the device into a USB mass-storage drive backed by the SD card
 * (hal_usb_msc_*). While it does, the firmware has no SD card: /sd is unmounted, because a FAT
 * file system must never be mounted by two sides at once. This file is the policy around it.
 *
 * When: usb_tick() watches hal_usb_power() for a computer being plugged in and then follows
 * cfg.usb_mode: ask, share at once, or leave the port to the serial console. A computer that
 * was already there at boot does not count (the developer flashing the device, or the restart
 * the HAL may need to end a session): the cable has to be seen unplugged first. SETUP > Storage
 * can also start a session by hand (usb_share_request()).
 *
 * Where: sharing pulls the card away from whatever is running, so it never starts inside an
 * app. A request closes the running app through the normal app switch (sys_goto(), every app
 * unwinds on K_QUIT and saves what it has to save) and the session starts at the next tick,
 * which comes from the launcher. One case stays open on purpose: an editor with unsaved text
 * may answer the switch with "keep editing"; the session then runs on top of it, which is
 * harmless because the editor holds its text in memory and no file open. A GPX track being
 * recorded is the one background writer; sharing is refused until it is stopped.
 *
 * The session itself is a modal page: it keeps calling in_get(), so the housekeeping (mesh
 * radio, battery, GPS) goes on, and it ends when the computer ejects the drive or the user
 * presses a key. */
#include "core/bd.h"
#include "core/sys_i.h"
#include "core/usb.h"
#include "hal/hal.h"
#include "modules/map/map.h"

#define USB_SETTLE_MS  800                   /* a computer must be seen this long before we react */
#define USB_UNPLUG_MS  3000                  /* ...and unseen this long to count as unplugged */
#define USB_PAGE_MS    500                   /* refresh period of the session page */
#define USB_TEXT_COL   1                     /* left margin of the page text */

static bool armed;                           /* the next computer seen is a new connection */
static bool want_start;                      /* a session was requested: start it at the next tick */
static bool busy;                            /* a dialog or the session page of this file is open */
static uint32_t seen_since, unseen_since;    /* hal_ms() when the computer appeared / vanished, 0 = none */

/* Draw the session page. The lines are short enough for the larger font (40 columns). */
static void page_draw(void)
{
    int r = BODY_ROW + 1;
    const char *state = "waiting for the computer...";
    if (hal_usb_msc_ejected())
        state = "ejected by the computer";
    else if (hal_usb_power())
        state = "connected to the computer";
    ui_frame("USB DRIVE", "any key:stop sharing");
    tui_text(USB_TEXT_COL, r, "The SD card is shared with the", A_NORM);
    tui_text(USB_TEXT_COL, r + 1, "computer as a USB drive.", A_NORM);
    tui_text(USB_TEXT_COL, r + 3, state, A_HI);
    tui_text(USB_TEXT_COL, r + 5, "The device cannot use the card now:", A_DIM);
    tui_text(USB_TEXT_COL, r + 6, "/sd is back when sharing stops.", A_DIM);
    tui_text(USB_TEXT_COL, r + 8, "When you are done, eject the drive", A_NORM);
    tui_text(USB_TEXT_COL, r + 9, "on the computer, then press a key.", A_NORM);
}

/* Run one sharing session: start the drive, show the page until the computer ejects the
 * drive or the user stops it, then take the card back. Must be called with no app running. */
static void session(void)
{
    busy = true;
    ui_busy("starting the USB drive...");
    if (!hal_usb_msc_start()) {
        ui_msg("USB DRIVE", "The SD card could not be shared with the computer.");
        busy = false;
        return;
    }
    for (;;) {
        page_draw();
        int k = in_get(USB_PAGE_MS);
        if (hal_usb_msc_ejected())            /* the computer is done with it */
            break;
        if (k == K_QUIT) {                    /* a global shortcut asked for an app: not while sharing */
            sys_take_pending();
            continue;
        }
        if (k == K_NONE || k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT)
            continue;                         /* a nudge of the trackball is not "a key" */
        /* no computer on the other end (charger, cable pulled before it started): nothing to lose */
        if (!hal_usb_power())
            break;
        if (ui_confirm("The computer has not ejected the drive. Stop anyway? "
                       "Files it is still writing may be lost or damaged."))
            break;
    }
    ui_busy("stopping the USB drive...");
    cfg_save();                               /* hal_usb_msc_stop() may have to restart the device */
    hal_usb_msc_stop();
    busy = false;
    armed = false;                            /* the same cable must not start the next session */
    seen_since = unseen_since = 0;
    if (hal_sd_ok())
        ui_toast("USB drive stopped: SD card is back");
    else
        ui_msg("USB DRIVE",
               "The SD card could not be mounted again. Try SETUP > Storage > Mount SD card again.");
    sys_goto(ACT_HOME);                       /* restart the launcher: the apps on the card may differ now */
}

/* Ask for a sharing session; see core/usb.h. */
bool usb_share_request(void)
{
    if (hal_usb_msc_active() || want_start)
        return true;
    if (!hal_sd_ok()) {
        ui_toast("no SD card to share");
        return false;
    }
    if (map_track_on()) {                     /* it appends to a file on the card every few seconds */
        busy = true;
        ui_msg("USB DRIVE", "A GPX track is being recorded. Stop it in MAP before sharing the SD card.");
        busy = false;
        return false;
    }
    want_start = true;
    sys_goto(ACT_HOME);                       /* close the running app; the session starts in the launcher */
    return true;
}

/* Called from sys_tick() when the UI may draw (about four times a second, never while an app
 * switch is pending): starts a requested session, and reacts to a computer being plugged in
 * according to cfg.usb_mode. */
void usb_tick(void)
{
    if (!BD_USB_DRIVE)
        return;
    uint32_t now = hal_ms();
    if (busy)
        return;
    if (want_start) {                         /* the app switch is over: we are in the launcher */
        want_start = false;
        session();
        return;
    }

    if (!hal_usb_power()) {                   /* unplugged for a while: the next computer is a new one */
        seen_since = 0;
        if (!unseen_since)
            unseen_since = now ? now : 1;
        if (now - unseen_since >= USB_UNPLUG_MS)
            armed = true;
        return;
    }
    unseen_since = 0;
    if (!armed)
        return;
    if (!seen_since)
        seen_since = now ? now : 1;
    if (now - seen_since < USB_SETTLE_MS)
        return;

    armed = false;                            /* one reaction per connection */
    if (cfg.usb_mode == USB_SERIAL || !hal_sd_ok())
        return;
    if (map_track_on()) {                     /* do not offer what would be refused */
        ui_toast("GPX track running: SD card not shared");
        return;
    }
    if (cfg.usb_mode == USB_ASK) {
        busy = true;
        bool yes = ui_confirm("Share the SD card with the computer as a USB drive? "
                              "The running app is closed.");
        busy = false;
        if (!yes)
            return;
    }
    usb_share_request();
}
