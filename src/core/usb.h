/* BlackDeck - USB drive: what SETUP needs from core/usb.c. */
#ifndef USB_H
#define USB_H
#include <stdbool.h>

/* Ask for the SD card to be shared with the computer now. The running app is closed first
 * (the request is carried out from the launcher), so the caller must unwind when
 * sys_pending() is true afterwards. Returns false, after telling the user why, if sharing
 * cannot start: no card, or a GPX track is being recorded. */
bool usb_share_request(void);

#endif
