#include "modules/ui.h"

void notes_draw_row(int row, bool sel, const char *title, const char *date, uint32_t size)
{
    int col = COLS - 13;
    tui_textn(0, row, COLS, "", sel ? A_INV : A_NORM);
    tui_textn(col, row, 12, date, sel ? A_INV : A_DIM);
    col -= 14;
    tui_printf(col, row, sel ? A_INV : A_DIM, "%7u B", (unsigned)size);
    tui_textn(1, row, col - 1, title, sel ? A_INV : A_NORM);
}

void app_notes(void)
{
    notes_run("n:new  Enter:open  d:delete  Esc:back");
}
