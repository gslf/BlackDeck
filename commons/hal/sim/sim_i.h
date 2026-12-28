/* BlackDeck - desktop simulator: internal header of commons/hal/sim.
 *
 * The simulator implements hal/hal.h on a PC. Its files:
 *   sim_main.c    program entry, command line, BMP screenshots
 *   sim_script.c  headless mode: runs a test script instead of taking live input
 *   sim_window.c  interactive mode: SDL2 window, keyboard and mouse
 *   hal_sim.c     the HAL proper: clock, display, input, power, storage
 *   sim_radio.c   fake WiFi, GPS and LoRa radio
 *   sim_bt.c      fake Bluetooth: neighbours and the scriptable phone-app link
 *
 * Input flows one way: the script runner or the SDL window writes keys, trackball steps and
 * touches into the state declared here, and the hal_*_read() functions in hal_sim.c hand it
 * to the firmware. */
#ifndef BD_HAL_SIM_I_H
#define BD_HAL_SIM_I_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "core/bd.h"
#include "hal/hal.h"

/* ---- set from the command line (sim_main.c) ---- */
extern char  sim_root[512];                  /* host directory that holds the fake /sd, /int and cfg.bin */
extern FILE *sim_script;                     /* open test script; NULL = interactive run with a window */
extern int   sim_scale;                      /* window pixels per LCD pixel */

/* ---- simulated device state (hal_sim.c) ---- */
extern uint16_t sim_lcd[LCD_W * LCD_H];      /* what the firmware has put on the "panel", RGB565 */
extern bool     sim_lcd_dirty;               /* sim_lcd changed since the window last showed it */
extern int      sim_ball_dx, sim_ball_dy;    /* trackball steps not yet read by the firmware */
extern bool     sim_ball_pressed;            /* trackball button held */
extern bool     sim_mod_held;                /* keyboard modifier key held (scripts only) */
extern hal_touch_t sim_touch;
extern bool sim_tap;                         /* one-shot touch in scripts */
extern bool sim_held[128];                   /* base keys down */
extern int      sim_blits, sim_blit_px;      /* statistics: hal_lcd_blit() calls and pixels copied */

uint32_t sim_real_ms(void);                  /* wall-clock milliseconds since the first call */
void sim_key_push(int k);                    /* queue a key for hal_kbd_read(); dropped if there is no room */
bool sim_keys_pending(void);                 /* true while queued keys are waiting to be read */

/* ---- helpers ---- */
void sim_save_bmp(const char *path);         /* sim_main.c: write the screen as a 24-bit BMP */
void sim_script_step(void);                  /* sim_script.c: run the next script line when it is due */
void sim_window_open(void);                  /* sim_window.c: create the SDL window */
void sim_window_pump(void);                  /* sim_window.c: handle SDL events, refresh the window */
void sim_radio_inject(const char *hex);      /* sim_radio.c: make the fake LoRa radio "receive" a packet */
void sim_bt_inject(const char *hex);         /* sim_bt.c: the fake phone sends a link frame */
void sim_bt_connect(bool on);                /* sim_bt.c: the fake phone connects / disconnects */
void sim_bt_pair(uint32_t passkey);          /* sim_bt.c: the fake phone starts (code) / ends (0) pairing */

#endif
