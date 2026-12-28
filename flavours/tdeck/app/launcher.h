#pragma once
#define LAUNCHER_TITLE BD_LOGO " " BD_NAME
#define LAUNCHER_KEYS "type+enter:run  ^space:go menu"
#define SHORTCUT_W 5
#define NAME_W 12
#define DESC_COL 16
static inline void launcher_shortcut(int row, int key, bool selected)
{
    tui_char(COLS - 3, row, key, selected ? A_INV : A_DIM);
}
