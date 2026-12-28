#ifdef BD_SIM
/* A moving test pattern exercises the same UI and AVI writer without
 * requiring a webcam or accessing the host camera. */
#include "app/camera/sensor.h"
#include "hal/hal.h"
#include <jpeglib.h>

static uint16_t pixels[CAM_H][CAM_W];
static unsigned char *jpeg;
static unsigned long capacity;

bool sensor_start(void) { return true; }
void sensor_stop(void)
{
    free(jpeg);
    jpeg = NULL;
    capacity = 0;
}

const uint16_t *sensor_frame(void)
{
    static const uint16_t bars[] = { 0xeeee, 0xff20, 0x07df, 0x0700, 0xf81e, 0xf800, 0x001d, 0x0000 };
    int cursor = (hal_ms() / 4) % CAM_W;
    for (int y = 0; y < CAM_H; ++y)
        for (int x = 0; x < CAM_W; ++x)
            pixels[y][x] = abs(x - cursor) < 3 ? 0xffff : bars[x / 160];
    return pixels[0];
}

const uint8_t *sensor_jpeg(bool photo, uint32_t *bytes)
{
    struct jpeg_compress_struct c;
    struct jpeg_error_mgr errors;
    c.err = jpeg_std_error(&errors);
    jpeg_create_compress(&c);
    free(jpeg);
    jpeg = NULL;
    capacity = 0;
    jpeg_mem_dest(&c, &jpeg, &capacity);
    c.image_width = CAM_W;
    c.image_height = CAM_H;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, photo ? 88 : 68, TRUE);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < CAM_H) {
        uint8_t rgb[CAM_W*3], *row = rgb;
        for (int x = 0; x < CAM_W; ++x) {
            uint16_t p = pixels[c.next_scanline][x];
            rgb[x*3] = p >> 8 & 248;
            rgb[x*3+1] = p >> 3 & 252;
            rgb[x*3+2] = p << 3;
        }
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    *bytes = capacity;
    return jpeg;
}
#endif
