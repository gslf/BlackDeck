/* BlackDeck - T-Deck keyboard decoding (portable part; the I2C reads are in the HAL).
 *
 * The keyboard MCU has two modes. "Key" mode sends one finished character per
 * press and says nothing about the microphone key. "Raw" mode (keyboard
 * firmware from June 2025 on) sends the state of every key, five bytes, one per
 * matrix column: that is what lets the microphone key work as a held modifier.
 * We ask for raw mode and work out from the answers which one we got.
 *
 * How the HAL uses it: kbm_reset() once, then at every poll one I2C read handed
 * to kbm_feed() (while kbm_mode() is KBM_PROBING or KBM_RAW) or to
 * kbm_feed_key() (KBM_KEY), and kbm_pop() until it returns 0. */
#ifndef BD_KBD_H
#define BD_KBD_H
#include <stdbool.h>
#include <stdint.h>

/* Which mode the keyboard is in: not known yet, raw, key. */
enum { KBM_PROBING, KBM_RAW, KBM_KEY };

/* Forget everything and start probing again. */
void kbm_reset(void);

/* Current mode, one of the KBM_ values. */
int  kbm_mode(void);

void kbm_force_key(void);                   /* 5-byte reads do not work with this keyboard */
void kbm_feed(const uint8_t b[5], uint32_t now_ms);   /* one I2C read of 5 bytes (probing / raw mode) */
void kbm_feed_key(uint8_t c, uint32_t now_ms);        /* one I2C read of 1 byte (key mode) */
int  kbm_pop(void);                          /* next key: ASCII, 13, 8 or CHORD(c); 0 if none */
bool kbm_held(int key);                     /* base-layer key held (raw mode) */
bool kbm_mod(void);                          /* microphone key held (raw mode) */
#endif
