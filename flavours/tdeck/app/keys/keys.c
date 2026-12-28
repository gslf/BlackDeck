#include "modules/ui.h"

/* The help text, one list row per string. */
static const char *const help[] = {
    "",
    "\x01" "EVERYWHERE",
    "^ is the microphone key: hold it",
    "  and press another key",
    "  (old keyboards: hold \xE2\x80\xA2 instead)",
    "hold \xE2\x80\xA2 half a second    back",
    "^q                     back / close",
    "^space                 GO menu, then letter",
    "^Shift+letter          jump straight there",
    "roll \xE2\x80\xA2                  move, \xE2\x80\xA2 click: select",
    "",
    "\x01" "EDITOR / NOTES",
    "\xE2\x80\xA2 click                 menu",
    "^s save   ^w save as",
    "^f find   ^n find next",
    "^t top    ^b bottom",
    "^u/d page up/down",
    "^k delete line  ^i info",
    "",
    "\x01" "FILES",
    "enter open   bksp parent folder",
    "space actions   a-z jump to name",
    "",
    "\x01" "IMAGES",
    "+ - zoom   roll pan / next image",
    "n p next/previous   i info bar",
    "",
    "\x01" "VIDEO",
    "space pause   left/right seek 5 s",
    "i info bar",
    "",
    "\x01" "APPS (.bda programs)",
    "^q stop a running program",
};

void app_keys(void)
{
    keys_run(help, ARRAY_N(help));
}
