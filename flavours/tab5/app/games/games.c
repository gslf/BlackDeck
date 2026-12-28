#include "modules/games/games_i.h"
#include "modules/ui.h"

const game_info_t games_info[N_GAMES] = {
    { "SERPENT", "eat, grow, don't bite yourself" },
    { "STACK",   "drop the blocks, clear the lines" },
    { "WALL",    "bat the ball, break the bricks" },
    { "MINES",   "clear the field, trust the numbers" },
    { "DUEL",    "paddle duel, first to nine" },
};

void app_games(void)
{
    arcade_run(3, "Enter:play  1-5:pick  arrows:move  Esc:back");
}
