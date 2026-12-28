#include "core/bd.h"
#include "modules/voice/voice.h"

void app_voice(void)
{
    voice_run("R:record  Enter:play  Space:stop  T:test speaker  D:delete  Esc:back", true);
}
