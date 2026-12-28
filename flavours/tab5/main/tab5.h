#pragma once
#include "core/bd.h"

void tab5_display_init(void);
void tab5_keyboard_init(void);
void tab5_audio_init(void);
int tab5_hid_key(uint8_t modifiers, uint8_t usage);

/* Native landscape coordinates on a portrait scan-out panel. */
enum { PANEL_W = LCD_H, PANEL_H = LCD_W };

static inline int tab5_pixel(int x, int y, bool flip)
{
    return flip ? (PANEL_H - 1 - x) * PANEL_W + y : x * PANEL_W + PANEL_W - 1 - y;
}

static inline bool tab5_landscape(int *x, int *y, bool flip)
{
    int px = *x, py = *y;
    if ((unsigned)px >= PANEL_W || (unsigned)py >= PANEL_H)
        return false;
    *x = flip ? PANEL_H - 1 - py : py;
    *y = flip ? px : PANEL_W - 1 - px;
    return true;
}
