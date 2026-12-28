/* Native RGB565 scan-out. Keep the terminal and the touch transform in
 * the same coordinate system, including the 180 degree setup option. */
#include "tab5.h"
#include "hal/hal.h"
#include "bsp/esp-bsp.h"
#include "bsp/touch.h"
#include "esp_cache.h"
#include "driver/ppa.h"
#include "esp_lcd_panel_ops.h"

static ppa_client_handle_t rotator;
static esp_lcd_panel_handle_t panel;
static esp_lcd_touch_handle_t touch;
static uint16_t *pixels;
static bool flip, inverse, swap_rb;
_Static_assert(PANEL_W == BSP_LCD_H_RES && PANEL_H == BSP_LCD_V_RES, "native Tab5 resolution");

static uint16_t colour(uint16_t c)
{
    if (swap_rb)
        c = (c & 0x07e0) | (c >> 11) | (c << 11);
    return inverse ? (uint16_t)~c : c;
}

static void sync_rows(int first, int count)
{
    if (flip)
        first = PANEL_H - first - count;
    esp_cache_msync(pixels + first * PANEL_W, count * PANEL_W * sizeof(*pixels),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

/* Transpose small tiles for PSRAM locality. Every application pixel maps
 * to exactly one physical pixel, even in a partial redraw. */
void hal_lcd_blit(int x, int y, int w, int h, const uint16_t *fb)
{
    /* DMA2D + PPA for large native RGB565 updates. The blocking operation
     * includes cache maintenance. Small glyphs stay on the CPU, and we
     * always have a CPU path for inversion or unavailable hardware. */
    if (rotator && !inverse && w * h >= 32768 && h >= 32) {
        ppa_srm_oper_config_t op = {
            .in = {.buffer = fb, .pic_w = LCD_W, .pic_h = LCD_H, .block_w = w, .block_h = h,
                   .block_offset_x = x, .block_offset_y = y, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .out = {.buffer = pixels, .buffer_size = PANEL_W * PANEL_H * sizeof *pixels,
                    .pic_w = PANEL_W, .pic_h = PANEL_H, .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
                    .block_offset_x = flip ? y : PANEL_W - y - h,
                    .block_offset_y = flip ? PANEL_H - x - w : x},
            .rotation_angle = flip ? PPA_SRM_ROTATION_ANGLE_90 : PPA_SRM_ROTATION_ANGLE_270,
            .scale_x = 1, .scale_y = 1, .rgb_swap = swap_rb, .mode = PPA_TRANS_MODE_BLOCKING,
        };
        if (ppa_do_scale_rotate_mirror(rotator, &op) == ESP_OK)
            return;
        ppa_unregister_client(rotator);
        rotator = NULL;
    }
    for (int top = y; top < y + h; top += 16) {
        int bottom = MIN(y + h, top + 16);
        for (int col = x; col < x + w; ++col) {
            int dst = tab5_pixel(col, top, flip);
            int step = flip ? 1 : -1;
            if (!swap_rb && !inverse) {
                for (int row = top; row < bottom; ++row, dst += step)
                    pixels[dst] = fb[row * LCD_W + col];
            } else {
                for (int row = top; row < bottom; ++row, dst += step)
                    pixels[dst] = colour(fb[row * LCD_W + col]);
            }
        }
    }
    sync_rows(x, w);
}

void hal_lcd_config(bool rot180, bool invert, bool bgr)
{
    flip = rot180;
    inverse = invert;
    swap_rb = bgr;
}

void hal_backlight(int level) { bsp_display_brightness_set(CLAMP(level, 0, 16) * 100 / 16); }
void hal_lcd_sleep(bool sleep) { esp_lcd_panel_disp_on_off(panel, !sleep); }

void hal_touch_set(bool on) {}              /* the core already gates polling */

hal_touch_t hal_touch_read(void)
{
    esp_lcd_touch_point_data_t points[2];
    uint8_t count = 0;
    hal_touch_t result = {0};
    if (!touch || esp_lcd_touch_read_data(touch) != ESP_OK ||
        esp_lcd_touch_get_data(touch, points, &count, 2) != ESP_OK || !count) {
        return result;
    }
    for (int i = 0; i < count; ++i) {
        int x = points[i].x, y = points[i].y;
        if (!tab5_landscape(&x, &y, flip))
            continue;
        if (!result.count++) {
            result.x = x;
            result.y = y;
        } else {
            result.x2 = x;
            result.y2 = y;
            int dx = x - result.x, dy = y - result.y;
            result.span_sq = dx * dx + dy * dy;
        }
    }
    return result;
}

void tab5_display_init(void)
{
    bsp_display_config_t config = { .dsi_bus.lane_bit_rate_mbps = BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS };
    /* ST7121 needs the lower DSI lane rate used by the BSP's LVGL port.
     * The BSP itself detects and initializes the controller in all cases. */
    ESP_ERROR_CHECK(bsp_feature_enable(BSP_FEATURE_LCD, true));
    ESP_ERROR_CHECK(bsp_feature_enable(BSP_FEATURE_TOUCH, true));
    hal_sleep(500);
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (i2c_master_probe(bus, 0x55, 50) == ESP_OK) {
        i2c_device_config_t dev = { .device_address = 0x55, .scl_speed_hz = 100000 };
        i2c_master_dev_handle_t probe;
        if (i2c_master_bus_add_device(bus, &dev, &probe) == ESP_OK) {
            uint8_t reg[2] = {0}, version;
            if (i2c_master_transmit_receive(probe, reg, 2, &version, 1, 50) == ESP_OK && version == 1)
                config.dsi_bus.lane_bit_rate_mbps = 965;
            i2c_master_bus_rm_device(probe);
        }
    }
    bsp_lcd_handles_t lcd = {0};
    ESP_ERROR_CHECK(bsp_display_new_with_handles(&config, &lcd));
    panel = lcd.panel;
    ESP_ERROR_CHECK(esp_lcd_dpi_panel_get_frame_buffer(panel, 1, (void **)&pixels));
    memset(pixels, 0, PANEL_W * PANEL_H * sizeof(*pixels));
    sync_rows(0, PANEL_H);
    ppa_client_config_t client = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
    if (ppa_register_client(&client, &rotator) != ESP_OK)
        rotator = NULL;
    esp_lcd_panel_disp_on_off(panel, true);
    if (bsp_touch_new(NULL, &touch) != ESP_OK)
        touch = NULL;
}
