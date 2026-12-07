/* BlackDeck - cross-app internals: the few things one built-in app borrows
 * from another. The app entry points themselves (app_map, app_files,
 * edit_file, view_image...) are declared in core/bd.h. */
#ifndef APPS_H
#define APPS_H
#include "core/bd.h"

/* ---- text editor (editor/editor.c), used by NOTES ---- */
void edit_note(const char *vpath);           /* editor with silent autosave */

/* ---- image blitter (media/imgview.c), used by the image and the video viewers ---- */
/* jpeg_out_fn that copies decoded MCUs into the framebuffer at an offset (imgview.c) */
typedef struct { int ox, oy; uint32_t inv; } img_pos_t;   /* inv: 16.16 source step per screen pixel, 0 = 1:1 */
bool img_blit_cb(void *user, int x, int y, int w, int h, const uint16_t *px, int stride);

#endif
