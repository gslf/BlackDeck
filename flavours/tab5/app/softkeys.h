#pragma once
#include "core/bd.h"
#include "hal/hal.h"

bool softkeys_init(void);
bool softkeys_poll(hal_touch_t t, int flags, uint32_t now, int *key);
bool softkeys_held(int key);
void softkeys_close(void);
extern bool softkeys_drawing;
void softkeys_prepare(void);
const uint16_t *softkeys_row(int y, int first, int last, const uint16_t *app);
