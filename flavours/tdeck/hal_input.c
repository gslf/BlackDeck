/* BlackDeck - T-Deck Plus HAL: input devices.
 *
 * Trackball: four direction pins that toggle as the ball rolls (counted by edge interrupts)
 *            and a click switch.
 * Keyboard:  a separate ESP32-C3 on I2C0 at address 0x55. It is polled; the decoding of what
 *            it answers (raw key matrix or finished characters) is in flavours/tdeck/kbd.c.
 * Touch:     GT911 controller on the same I2C bus, polled, up to two fingers.
 *
 * In the emulator build (BD_QEMU) keys and the trackball come from hal_qemu.c instead. */
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/kbd.h"
#include "flavours/tdeck/board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"

#define KBD_ADDR 0x55                        /* I2C address of the keyboard MCU */
#define GT911_ADDR_A 0x5D                    /* the GT911 answers at one of two addresses, */
#define GT911_ADDR_B 0x14                    /* depending on its INT pin level at reset */
#define I2C_TIMEOUT_MS 20                    /* per transfer */

/* Commands understood by the keyboard firmware */
enum {
    KBD_CMD_BACKLIGHT = 0x01,                /* + 1 byte: key backlight brightness 0..255 */
    KBD_CMD_RAW_MODE = 0x03                  /* report raw key states (5 bytes) instead of characters */
};

/* Keyboard timing, all in milliseconds since boot or between events */
enum {
    KBD_BOOT_MS = 600,                       /* the keyboard MCU ignores commands this long after power-up */
    KBD_POLL_MS = 8,                         /* shortest time between two reads */
    KBD_PROBE_ASK_MS = 800,                  /* raw-mode request spacing while the mode is unknown */
    KBD_PROBE_ASKS = 4,                      /* ... and how many of them */
    KBD_REASK_MS = 10000,                    /* raw-mode request spacing once the mode is known */
    KBD_GIVE_UP_MS = 3000,                   /* failed 5-byte reads only count after this uptime */
    KBD_GIVE_UP_ERRS = 10                    /* consecutive failed reads that mean "classic keyboard" */
};

#define TOUCH_POLL_MS 25                     /* shortest time between two touch reads */

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t kbd_dev, touch_dev;       /* NULL when the device is missing */
static bool touch_on;
static hal_touch_t touch;                    /* cached until the next GT911 sample */
/* key backlight level: requested by the core / taken by the keyboard (-1 = nothing yet) */
static int kbd_light_want = -1, kbd_light_sent = -1;

volatile int board_ball_dx, board_ball_dy;
portMUX_TYPE board_ball_mux = portMUX_INITIALIZER_UNLOCKED;

/* ------------------------------------------------------------- trackball */

/* Edge interrupt of one direction pin (arg = its GPIO number): every edge is one step. */
static void IRAM_ATTR ball_isr(void *arg)
{
    int pin = (int)(intptr_t)arg;
    portENTER_CRITICAL_ISR(&board_ball_mux);
    if (pin == PIN_TB_UP)
        board_ball_dy--;
    else if (pin == PIN_TB_DOWN)
        board_ball_dy++;
    else if (pin == PIN_TB_LEFT)
        board_ball_dx--;
    else
        board_ball_dx++;
    portEXIT_CRITICAL_ISR(&board_ball_mux);
}

/* Return the trackball steps since the last call (dx > 0 right, dy > 0 down, already turned
 * to match the display orientation) and whether the ball is pressed right now. */
void hal_ball_read(int *dx, int *dy, bool *pressed)
{
    portENTER_CRITICAL(&board_ball_mux);
    *dx = board_ball_dx;
    *dy = board_ball_dy;
    board_ball_dx = board_ball_dy = 0;
    portEXIT_CRITICAL(&board_ball_mux);
    if (board_lcd_rot180 == 1) {
        *dx = -*dx;
        *dy = -*dy;
    }
    *pressed = gpio_get_level(PIN_TB_CLICK) == 0;
#ifdef BD_QEMU
    *pressed = qemu_ball_pressed();
#endif
}

/* -------------------------------------------------------------- keyboard */

/* Send the requested key backlight level to the keyboard if it has not taken it yet. */
static void kbd_light_flush(void)
{
    /* the keyboard MCU boots slower than we do: keep trying until it takes the value */
    if (!kbd_dev || kbd_light_want == kbd_light_sent || hal_ms() < KBD_BOOT_MS)
        return;
    uint8_t cmd[2] = { KBD_CMD_BACKLIGHT, (uint8_t)kbd_light_want };
    if (i2c_master_transmit(kbd_dev, cmd, 2, I2C_TIMEOUT_MS) == ESP_OK)
        kbd_light_sent = kbd_light_want;
}

/* Set the key backlight, level 0 (off) .. 255. */
void hal_kbd_light(int level)
{
    kbd_light_want = CLAMP(level, 0, 255);
    kbd_light_flush();
}

/* Poll the keyboard. Returns the next key (ASCII, 13, 8 or CHORD(c)) or 0 if there is none. */
int hal_kbd_read(void)
{
#ifdef BD_QEMU
    return qemu_kbd_read();
#endif
    uint8_t c = 0;
    if (!kbd_dev)
        return 0;
    kbd_light_flush();
    int k = kbm_pop();                        /* keys decoded earlier come first */
    if (k)
        return k;
    uint32_t now = hal_ms();
    static uint32_t last_poll, asked;         /* time of the last read / the last raw-mode request */
    static int asks;                          /* raw-mode requests sent so far */
    if (now - last_poll < KBD_POLL_MS)        /* the keyboard scans its matrix every 35 ms or so */
        return 0;
    last_poll = now;
    if (kbm_mode() == KBM_KEY) {              /* older keyboard firmware: one finished character per read */
        if (i2c_master_receive(kbd_dev, &c, 1, I2C_TIMEOUT_MS) == ESP_OK)
            kbm_feed_key(c, now);
        return kbm_pop();
    }
    /* ask for raw key states: a few times while we do not know (the keyboard boots slowly), then
     * now and then in case it restarted and fell back to its default mode */
    if (now > KBD_BOOT_MS &&
        (kbm_mode() == KBM_PROBING ? asks < KBD_PROBE_ASKS && now - asked > KBD_PROBE_ASK_MS
                                   : now - asked > KBD_REASK_MS)) {
        static const uint8_t raw_cmd = KBD_CMD_RAW_MODE;
        i2c_master_transmit(kbd_dev, &raw_cmd, 1, I2C_TIMEOUT_MS);
        asked = now;
        asks++;
    }
    uint8_t cols[5] = { 0, 0xFF, 0xFF, 0xFF, 0xFF };      /* one byte of key states per matrix column */
    static int errs;                          /* consecutive failed 5-byte reads */
    if (i2c_master_receive(kbd_dev, cols, 5, I2C_TIMEOUT_MS) == ESP_OK) {
        errs = 0;
        kbm_feed(cols, now);
    } else if (kbm_mode() == KBM_PROBING && now > KBD_GIVE_UP_MS && ++errs >= KBD_GIVE_UP_ERRS) {
        kbm_force_key();                      /* it only answers single bytes */
    }
    return kbm_pop();
}

bool hal_kbd_held(int key)
{
    return kbm_held(key);
}

/* True while the modifier (microphone) key is held; only known in raw mode. */
bool hal_kbd_mod(void)
{
    return kbm_mod();
}

/* One line for SETUP saying how the keyboard reports keys. */
bool hal_kbd_connected(void) { return true; }

const char *hal_kbd_mode(void)
{
    return kbm_mode() == KBM_RAW ? "raw: mic key is the modifier"
         : kbm_mode() == KBM_KEY ? "classic: hold the trackball"
                                 : "press a key to detect";
}

/* ----------------------------------------------------------------- touch */

/* Enable or disable touch polling; enabling has no effect without a touch controller. */
void hal_touch_set(bool on)
{
    touch_on = on && touch_dev;
    if (!touch_on)
        touch = (hal_touch_t){ 0 };
}

/* GT911 reports one 8-byte record per contact. The distance between two
 * contacts is unchanged by the display rotation or their order. */
hal_touch_t hal_touch_read(void)
{
    static uint32_t last_poll;
    uint32_t now = hal_ms();
    if (touch_on && now - last_poll >= TOUCH_POLL_MS) {
        /* GT911 registers (16-bit address, high byte first): 0x814E = status (bit 7: data ready,
         * low nibble: number of touch points), 0x8150.. = x and y of the first point, little-endian.
         * The status must be written back to zero to get the next sample. */
        static const uint8_t reg_status[2] = { 0x81, 0x4E }, reg_point[2] = { 0x81, 0x50 };
        static const uint8_t clear_status[3] = { 0x81, 0x4E, 0x00 };
        uint8_t status = 0, p[12];
        last_poll = now;
        if (i2c_master_transmit_receive(touch_dev, reg_status, 2, &status, 1, I2C_TIMEOUT_MS) == ESP_OK &&
            (status & 0x80)) {
            int points = status & 0x0F;
            if (points >= 1 && points <= 5 &&
                i2c_master_transmit_receive(touch_dev, reg_point, 2, p, points == 1 ? 4 : sizeof p,
                                            I2C_TIMEOUT_MS) == ESP_OK) {
                int raw_x = p[0] | p[1] << 8, raw_y = p[2] | p[3] << 8;       /* panel is 240x320 portrait */
                int sx = raw_y, sy = LCD_H - 1 - raw_x;                       /* turn to landscape */
                if (board_lcd_rot180 == 1) {
                    sx = LCD_W - 1 - sx;
                    sy = LCD_H - 1 - sy;
                }
                touch.x = CLAMP(sx, 0, LCD_W - 1);
                touch.y = CLAMP(sy, 0, LCD_H - 1);
                touch.count = MIN(points, 2);
                touch.span_sq = 0;
                if (points >= 2) {
                    int dx = CLAMP((p[8] | p[9] << 8), 0, LCD_H - 1) - CLAMP(raw_x, 0, LCD_H - 1);
                    int dy = CLAMP((p[10] | p[11] << 8), 0, LCD_W - 1) - CLAMP(raw_y, 0, LCD_W - 1);
                    touch.x2 = touch.x + (board_lcd_rot180 ? -dy : dy);
                    touch.y2 = touch.y + (board_lcd_rot180 ? dx : -dx);
                    touch.span_sq = dx * dx + dy * dy;
                }
            } else {
                touch = (hal_touch_t){ 0 };
            }
            i2c_master_transmit(touch_dev, clear_status, 3, I2C_TIMEOUT_MS);
        }
    }
    return touch;
}

/* ------------------------------------------------------------------ init */

/* Configure the trackball pins and their interrupts, start the I2C bus and attach the keyboard
 * and, if one answers, the touch controller. */
void board_input_init(void)
{
    static const int ball_pins[4] = { PIN_TB_UP, PIN_TB_DOWN, PIN_TB_LEFT, PIN_TB_RIGHT };
    gpio_install_isr_service(0);
    for (int i = 0; i < 4; i++) {
        gpio_config_t c = { .pin_bit_mask = 1ULL << ball_pins[i], .mode = GPIO_MODE_INPUT,
                            .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_ANYEDGE };
        gpio_config(&c);
        gpio_sleep_sel_dis(ball_pins[i]);     /* keep the pull-up in light sleep */
        gpio_isr_handler_add(ball_pins[i], ball_isr, (void *)(intptr_t)ball_pins[i]);
    }
    gpio_config_t click = { .pin_bit_mask = 1ULL << PIN_TB_CLICK, .mode = GPIO_MODE_INPUT,
                            .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&click);
    gpio_sleep_sel_dis(PIN_TB_CLICK);
    gpio_config_t touch_int = { .pin_bit_mask = 1ULL << PIN_TOUCH_INT, .mode = GPIO_MODE_INPUT };
    gpio_config(&touch_int);

    i2c_master_bus_config_t bc = { .i2c_port = I2C_NUM_0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = true };
    if (i2c_new_master_bus(&bc, &i2c_bus) != ESP_OK) {
        i2c_bus = NULL;
        return;
    }
    i2c_device_config_t kc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = KBD_ADDR,
                               .scl_speed_hz = 100000 };
    if (i2c_master_bus_add_device(i2c_bus, &kc, &kbd_dev) != ESP_OK)
        kbd_dev = NULL;
    for (int i = 0; i < 2 && !touch_dev; i++) {
        uint16_t addr = i ? GT911_ADDR_B : GT911_ADDR_A;
        if (i2c_master_probe(i2c_bus, addr, 50) == ESP_OK) {
            i2c_device_config_t tc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr,
                                       .scl_speed_hz = 400000 };
            if (i2c_master_bus_add_device(i2c_bus, &tc, &touch_dev) != ESP_OK)
                touch_dev = NULL;
        }
    }
}
