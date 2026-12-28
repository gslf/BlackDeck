/* Shared controllers. The selected flavour supplies app entry points and views. */
#pragma once
#include "core/apps.h"

typedef struct {
    const char *name;
    const char *desc;
    void (*open)(void);
} setup_page_t;
extern const char *const font_names[];
void setup_about(void);
void setup_reset(void);
void setup_run(const setup_page_t *menu, int count);
void keys_run(const char *const *help, int count);
void ed_run(const char *path, bool autosave, const char *controls);
void map_help(void);
void map_run(int initial_lat, const char *hints);
void chess_piece(int x, int y, const uint8_t layers[3][72], color_t edge, color_t body);
void chess_run(void);
void arcade_run(int spacing, const char *hints);
void files_run(const char *hints);
void files_draw_row(int row, bool selected, bool volume, const fs_ent_t *entry, const char *name, const char *size);
void notes_run(const char *hints);
void notes_draw_row(int row, bool selected, const char *title, const char *date, uint32_t size);
void scripts_run(int name_width);
void image_run(const char *path, int pan_x, int pan_y);
void video_run(const char *path, bool touch_seek);
