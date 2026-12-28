#include "modules/ui.h"

/* The key help page. */
void map_help(void)
{
    ui_msg("MAP", "Trackball: move   pinch or + -: zoom\nc or click: my position (follows the GPS)\n"
                  "g: go to a city or to lat,lon\nk: mark this place   j: marks   x: delete mark\n"
                  "r: record a GPX track (keeps going in the background)\n"
                  "w: whole world        p: packs and GPS\n\n"
                  "Street detail needs map packs in /sd/maps.");
}

void app_map(void)
{
    map_run(20, "+-:zoom g:go to c:me k:mark r:track ?:help");
}
