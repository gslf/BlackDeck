#include "modules/ui.h"
#include "app/chess/layout.h"

void chess_piece(int x, int y, const uint8_t s[3][72], color_t edge, color_t body)
{
    gfx_bitmap(x, y, SQP, SQP, s[0], 1, edge);
    gfx_bitmap(x, y, SQP, SQP, s[1], 1, body);
    gfx_bitmap(x, y, SQP, SQP, s[2], 1, edge);
}

void app_chess(void)
{
    chess_run();
}
