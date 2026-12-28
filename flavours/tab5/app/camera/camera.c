#include "core/sys_i.h"
#include "app/camera/avi.h"
#include "app/camera/sensor.h"
#include "modules/capture.h"
#include "hal/hal.h"

#define DCIM "/sd/DCIM"
_Static_assert(LCD_W == CAM_W && LCD_H == CAM_H, "camera preview dimensions");

static bool photo(void)
{
    char path[80];
    uint32_t size;
    const uint8_t *jpeg = sensor_jpeg(true, &size);
    if (!jpeg || !size || !capture_path(path, sizeof path, DCIM, "IMG-", "jpg"))
        return false;
    if (!fs_write_all(path, jpeg, size)) {
        fs_remove(path);
        return false;
    }
    ui_toast("Saved %s", path);
    return true;
}

static bool finish(movie_t *movie, const char *path)
{
    bool ok = movie_finish(movie);
    if (!movie->frames) fs_remove(path);
    if (ok) ui_toast("Saved %s", path);
    return ok;
}

void app_camera(void)
{
    if (!hal_sd_ok()) {
        ui_msg("CAMERA", "Insert a microSD card for photos and videos.");
        return;
    }
    ui_busy("Starting camera...");
    if (!sensor_start()) {
        ui_msg("CAMERA", "Camera unavailable. Check the sensor and restart.");
        return;
    }
    movie_t movie = {0};
    char path[80];
    const char *error = NULL;
    uint32_t next = hal_ms();
    ui_frame("CAMERA", COLS >= 100
        ? "    [ Enter ] Photo                    [ V ] Video / Stop                   [ Esc ] Back"
        : "  [ Enter ] Photo             [ V ] Video / Stop           [ Esc ] Back");
    for (;;) {
        const uint16_t *frame = sensor_frame();
        if (!frame) {
            error = "Lost camera signal.";
            break;
        }
        /* Only the preview has bars. The stored frame includes all 720 rows. */
        int bottom = (ROWS - 1) * FH;
        gfx_blit(0, FH, LCD_W, bottom - FH, frame + FH * LCD_W);
        uint32_t now = hal_ms();
        if (movie.f && (int32_t)(now - next) >= 0) {
            uint32_t size;
            const uint8_t *jpeg = sensor_jpeg(false, &size);
            if (!jpeg || !movie_add(&movie, jpeg, size)) {
                error = "Video stopped. Check storage and available space.";
                break;
            }
            next = now + 100;
            unsigned sec = (now - movie.started) / 1000;
            tui_printf(10, 0, A_HINV, " REC %02u:%02u ", sec/60, sec%60);
        }
        ui_tick();
        int k = in_get_ex(30, IN_STREAM);
        if (k == K_TOUCH && in_ty >= bottom)
            k = in_tx < LCD_W / 3 ? K_ENTER : in_tx < LCD_W * 2 / 3 ? 'v' : K_ESC;
        if (IS_BACK(k)) break;
        if (k == 'v' || k == 'V') {
            if (movie.f) {
                if (!finish(&movie, path)) {
                    error = "Could not finalize the video.";
                    break;
                }
                ui_status();
            } else if (capture_path(path, sizeof path, DCIM, "VID-", "avi") && movie_start(&movie, path)) {
                next = movie.started;
            } else {
                error = "Cannot create video in " DCIM;
                break;
            }
        } else if ((k == K_ENTER || k == K_OK || k == ' ') && !photo()) {
            ui_toast("Photo failed. Check SD card.");
        }
    }
    if (movie.f && !finish(&movie, path) && !error) error = "Could not finalize the video.";
    sensor_stop();
    in_activity();
    if (error && !sys_pending()) ui_msg("CAMERA", "%s", error);
}
