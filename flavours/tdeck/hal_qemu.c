/* BlackDeck - T-Deck Plus HAL: test console of the emulator build.
 *
 * Compiled to nothing unless BD_QEMU is defined (PlatformIO environment "qemu"), i.e. when the
 * firmware is built for Espressif's QEMU and driven by tools/qemu/run.py. The emulator has
 * no keyboard and no trackball, so both are fed from UART0: printable bytes are keys, a few
 * control bytes move or press the trackball, and some more trigger self-tests whose results
 * are printed as "#..." lines for the test driver. */
#ifdef BD_QEMU
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/board.h"

#include "esp_heap_caps.h"
#include "esp_rom_serial_output.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void chess_bench(void);                      /* app/chess: search benchmark, prints its own report */
void crypto_kat(char *out, size_t n);        /* mesh/crypto: known-answer tests, report into out */

/* Control bytes of the test console */
enum {
    QC_BALL_UP = 0x11,                       /* trackball: one step up */
    QC_BALL_DOWN = 0x12,
    QC_BALL_LEFT = 0x13,
    QC_BALL_RIGHT = 0x14,
    QC_CLICK = 0x15,                         /* trackball pressed for 120 ms: click */
    QC_HOLD = 0x16,                          /* pressed for 350 ms: the next key is a chord */
    QC_LONG_HOLD = 0x17,                     /* pressed for 800 ms: back */
    QC_STAT = 0x1D,                          /* print stack / heap statistics */
    QC_CHESS_BENCH = 0x1E,                   /* run the chess benchmark */
    QC_CRYPTO_KAT = 0x1F                     /* run the crypto known-answer tests */
};

static uint32_t qemu_press_until;            /* hal_ms() time until which the trackball counts as pressed */

/* True while a simulated trackball press (QC_CLICK, QC_HOLD, QC_LONG_HOLD) lasts. */
bool qemu_ball_pressed(void)
{
    return (int32_t)(qemu_press_until - hal_ms()) > 0;
}

/* Emulator replacement for the keyboard poll: take one byte from UART0. Returns it as a key,
 * or 0 if there was none or it was a control byte (which is acted on here). */
int qemu_kbd_read(void)
{
    uint8_t c = 0;
    if (esp_rom_output_rx_one_char(&c) != 0)
        return 0;
    switch (c) {                              /* control bytes drive the trackball: one step each */
    case QC_BALL_UP:
        board_ball_dy -= CLAMP(cfg.ball_sens, 1, 5);
        return 0;
    case QC_BALL_DOWN:
        board_ball_dy += CLAMP(cfg.ball_sens, 1, 5);
        return 0;
    case QC_BALL_LEFT:
        board_ball_dx -= CLAMP(cfg.ball_sens, 1, 5);
        return 0;
    case QC_BALL_RIGHT:
        board_ball_dx += CLAMP(cfg.ball_sens, 1, 5);
        return 0;
    case QC_CLICK:
        qemu_press_until = hal_ms() + 120;
        return 0;
    case QC_HOLD:                             /* held: next key is a chord */
        qemu_press_until = hal_ms() + 350;
        return 0;
    case QC_LONG_HOLD:                        /* long hold: back */
        qemu_press_until = hal_ms() + 800;
        return 0;
    case QC_CHESS_BENCH:
        chess_bench();
        return 0;
    case QC_CRYPTO_KAT: {                     /* crypto known answers + timing, see tools/mesh/kat.c */
        static char kat_out[200];
        uint32_t t0 = hal_ms();
        crypto_kat(kat_out, sizeof kat_out);
        printf("\n%s\n#KATMS %u\n", kat_out, (unsigned)(hal_ms() - t0));
        return 0;
    }
    case QC_STAT:
        printf("\n#STAT stack_free=%u heap_int=%u heap_int_min=%u psram=%u psram_min=%u ms=%u\n",
               (unsigned)uxTaskGetStackHighWaterMark(NULL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM), (unsigned)hal_ms());
        return 0;
    }
    return c;
}
#endif
