#include "core/bd.h"
#include "modules/voice/voice.h"

void app_voice(void)
{
    voice_run("r:rec enter:play t:test d:del ^q:back", false);
}
