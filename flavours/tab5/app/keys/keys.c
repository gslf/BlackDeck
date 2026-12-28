#include "modules/ui.h"

/* The help text, one list row per string. */
static const char *const help[] = {
    "",
    "\x01" "EVERYWHERE",
    "^ is Ctrl on the Tab5 Keyboard",
    "Esc                    back",
    "Arrows                 move",
    "Enter                  select",
    "^q                     back / close",
    "^space                 GO menu, then letter",
    "Ctrl+letter           open from Home",
    "",
    "Ctrl+V / Ctrl+R        Camera / Voice from Home",
    "",
    "\x01" "EDITOR / NOTES",
    "Ctrl+Enter             menu",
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
    "+ - zoom   arrows pan / next image",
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
