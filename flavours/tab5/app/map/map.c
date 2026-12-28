#include "modules/ui.h"

void map_help(void)
{
    ui_msg("MAP", "Arrows pan the map. Tap to centre or pinch to zoom.\n"
                  "g  Find a city or coordinates\nk  Mark the centre\nj  List marks\n"
                  "x  Delete a mark\nw  World view\np  Map packs");
}

void app_map(void)
{
    map_run(0, "arrows:pan  +/-:zoom  g:go to  k:mark  j:marks  w:world  ?:help  Esc:back");
}
