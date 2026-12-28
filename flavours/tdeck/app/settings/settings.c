#include "modules/settings/settings_i.h"
#include "modules/ui.h"

static const setup_page_t menu[] = {
    { "Display",          "brightness, theme, font",     settings_page_display },
    { "Keyboard & input", "backlight, trackball, touch", settings_page_input },
    { "Sound",            "volume, key click",           settings_page_sound },
    { "WiFi",             "networks, NTP",               settings_page_wifi },
    { "Bluetooth",        "visibility, scan",            settings_page_bt },
    { "GPS",              "receiver, position",          settings_page_gps },
    { "Date & time",      "zone, clock",                 settings_page_time },
    { "Power",            "battery, CPU, sleep",         settings_page_power },
    { "Storage",          "SD card, internal flash",     settings_page_storage },
    { "About",            "version, memory",             setup_about },
    { "Reset settings",   "factory defaults",            setup_reset },
};

void app_settings(void)
{
    setup_run(menu, ARRAY_N(menu));
}
