#include "modules/ui.h"

void files_draw_row(int row, bool sel, bool volume, const fs_ent_t *entry, const char *name, const char *size)
{
    int width = volume ? 13 : 7;
    int col = COLS - width - 1;
    char pad[16];
    snprintf(pad, sizeof pad, "%*s", width, size);
    tui_char(0, row, ' ', sel ? A_INV : A_NORM);
    tui_textn(col, row, width, pad, sel ? A_INV : A_DIM);
    tui_char(COLS - 1, row, ' ', sel ? A_INV : A_NORM);
    tui_textn(1, row, col - 1, name, sel ? A_INV : entry->dir ? A_HI : A_NORM);
}

void app_files(void)
{
    files_run("enter:open bksp:up space:menu a-z:jump ^q:back");
}
