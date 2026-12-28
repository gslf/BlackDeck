#pragma once
#include <stdbool.h>
#include "sdkconfig.h"

/* A board with a separate wireless controller powers and connects it on demand. */
#ifdef CONFIG_ESP_HOSTED
bool board_radio_ready(void);
#else
static inline bool board_radio_ready(void) { return true; }
#endif
