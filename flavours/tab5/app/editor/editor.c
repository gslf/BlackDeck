#include "modules/ui.h"

static const char hints[] = "Ctrl+Enter:menu  Ctrl+S:save  Ctrl+F:find  Ctrl+Z:undo  Esc:close";

/* Opens a file in the editor (asks before discarding unsaved changes). */
void edit_file(const char *vpath)
{
    ed_run(vpath, false, hints);
}

/* Opens a note: same editor, but it saves by itself and never asks. */
void edit_note(const char *vpath)
{
    ed_run(vpath, true, hints);
}

/* The EDIT app: a new untitled text. */
void app_editor(void)
{
    ed_run(NULL, false, hints);
}
