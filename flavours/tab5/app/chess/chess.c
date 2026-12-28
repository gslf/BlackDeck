#include "modules/ui.h"
#include "app/chess/layout.h"

void chess_piece(int x, int y, const uint8_t s[3][72], color_t edge, color_t body)
{
    gfx_bitmap(x + 14, y + 14, 24, 24, s[0], 2, edge);
    gfx_bitmap(x + 14, y + 14, 24, 24, s[1], 2, body);
    gfx_bitmap(x + 14, y + 14, 24, 24, s[2], 2, edge);
}

void app_chess(void)
{
    chess_run();
}
