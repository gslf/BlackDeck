/* M5Stack A164 on Ext.Port1. Poll the FIFO, since INT is latched even
 * after the last event has been read. Retry when attached after boot. */
#include "tab5.h"
#include "hal/hal.h"
#include "bsp/esp-bsp.h"

enum { ADDRESS = 0x6d, INTERRUPT = 1, EVENTS = 2, BRIGHTNESS = 3, MODE = 0x10, HID = 0x30 };
static i2c_master_dev_handle_t keyboard;
static bool ready;
static uint8_t brightness;
static int held;
static uint32_t retry, repeat;

static bool write_reg(uint8_t reg, uint8_t value)
{
    uint8_t data[] = { reg, value };
    return i2c_master_transmit(keyboard, data, sizeof data, 20) == ESP_OK;
}

static bool read_reg(uint8_t reg, uint8_t *data, size_t size)
{
    return i2c_master_transmit_receive(keyboard, &reg, 1, data, size, 20) == ESP_OK;
}

void tab5_keyboard_init(void)
{
    esp_io_expander_handle_t io = bsp_io_expander_init();
    if (!io || esp_io_expander_set_dir(io, IO_EXPANDER_PIN_NUM_2, IO_EXPANDER_OUTPUT) != ESP_OK ||
        esp_io_expander_set_level(io, IO_EXPANDER_PIN_NUM_2, 1) != ESP_OK ||
        esp_io_expander_set_output_mode(io, IO_EXPANDER_PIN_NUM_2, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL) != ESP_OK)
        return;                              /* EXT5V_EN */
    i2c_master_bus_config_t bus = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_0, .scl_io_num = GPIO_NUM_1,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t port;
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ADDRESS, .scl_speed_hz = 100000,
    };
    if (i2c_new_master_bus(&bus, &port) == ESP_OK)
        i2c_master_bus_add_device(port, &dev, &keyboard);
}

int hal_kbd_read(void)
{
    if (!keyboard)
        return K_NONE;
    uint32_t now = hal_ms();
    if (!ready) {
        if ((int32_t)(now - retry) < 0)
            return K_NONE;
        retry = now + 1000;
        if (!write_reg(MODE, 1) || !write_reg(BRIGHTNESS, brightness))
            return K_NONE;
        ready = true;
    }
    uint8_t count, event[2];
    if (!read_reg(EVENTS, &count, 1) || count > 32 || (count && !read_reg(HID, event, 2))) {
        ready = false;
        held = 0;
        retry = now + 1000;
        return K_NONE;
    }
    if (count) {
        if (count == 1)
            write_reg(INTERRUPT, 0);
        held = tab5_hid_key(event[0], event[1]);
        repeat = now + 450;
        return held;
    }
    if ((held == K_BKSP || (held >= K_UP && held <= K_RIGHT)) && (int32_t)(now - repeat) >= 0) {
        repeat = now + 70;
        return held;
    }
    return K_NONE;
}

void hal_kbd_light(int level)
{
    brightness = CLAMP(level, 0, 255) * 100 / 255;
    if (ready)
        write_reg(BRIGHTNESS, brightness);
}

bool hal_kbd_connected(void) { return ready; }
const char *hal_kbd_mode(void) { return ready ? "Tab5 HID" : "disconnected"; }
bool hal_kbd_held(int key) { return held && held == key; }
bool hal_kbd_mod(void) { return false; }     /* chord already decoded */
void hal_ball_read(int *dx, int *dy, bool *pressed)
{
    *dx = *dy = 0;
    *pressed = false;
}
