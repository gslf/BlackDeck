#include "modules/ui.h"

void app_apps(void)
{
    scripts_run(COLS >= 50 ? 14 : 11);
}
