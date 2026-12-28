#pragma once
#define LAUNCHER_TITLE BD_LOGO " " BD_NAME "   /   TAB5"
#define LAUNCHER_KEYS "Type to filter   Enter:open   Ctrl+Space:GO   Esc:clear"
#define SHORTCUT_W 10
#define NAME_W 24
#define DESC_COL 30
static inline void launcher_shortcut(int row, int key, bool selected)
{
    tui_printf(COLS - 9, row, selected ? A_INV : A_DIM, "Ctrl+%c", key);
}
