/* BlackDeck - hardware abstraction. Two implementations:
 *   hal/esp plus flavours/<board> for ESP-IDF devices
 *   hal/sim  desktop simulator (SDL2 window or scripted headless run)
 *
 * Everything hardware-specific sits behind this header; the rest of the firmware is portable
 * C. A function whose device is missing reports "nothing" (0, false, an empty result)
 * instead of failing. */
#ifndef HAL_H
#define HAL_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* ------------------------------------------------------------------ system */
void     hal_setup(void);                    /* bring up the board; call once, before anything else */
uint32_t hal_ms(void);                       /* milliseconds since start (wraps after ~49 days) */
void     hal_sleep(int ms);                  /* wait; ms <= 0 returns at once */
void     hal_nap(int ms);                    /* low-power wait while the screen is off */
void     hal_restart(void);                  /* reboot the device */
void     hal_cpu_mhz(int mhz);               /* set the CPU clock frequency */
void     hal_sysinfo(char *buf, int n);      /* multi-line, '\n' separated */

/* ----------------------------------------------------------------- display */
/* fb is a full LCD_W-stride RGB565 buffer, the rect is what changed */
void hal_lcd_blit(int x, int y, int w, int h, const uint16_t *fb);
void hal_lcd_config(bool rot180, bool invert, bool bgr);   /* orientation, colour inversion, colour order */
void hal_lcd_sleep(bool sleep);              /* panel sleep mode on / off */
void hal_backlight(int level);               /* 0..16 */
void hal_kbd_light(int level);               /* 0..255 */

/* ------------------------------------------------------------------- input */
int  hal_kbd_read(void);                     /* ASCII, CHORD(c), K_* codes or 0 */
bool hal_kbd_held(int key);                 /* held base key, false on character-only keyboards */
bool hal_kbd_connected(void);              /* removable Tab5 keyboard */
bool hal_kbd_mod(void);                      /* modifier (microphone) key held right now */
const char *hal_kbd_mode(void);              /* how the keyboard reports keys, for SETUP */
void hal_ball_read(int *dx, int *dy, bool *pressed);   /* steps since last call */
typedef struct {
    int x, y;                                /* first finger, LCD coordinates */
    int x2, y2;                              /* second contact, if present */
    int span_sq;                             /* squared distance between two fingers, 0 for a tap */
    int count;                               /* 0, 1 or 2 (two or more fingers) */
} hal_touch_t;
hal_touch_t hal_touch_read(void);
void hal_touch_set(bool on);                 /* enable / disable touch polling */

/* ----------------------------------------------------------- power / sound */
int  hal_batt_mv(void);                      /* 0 if unknown */
bool hal_usb_power(void);                    /* a USB host is attached (the board has no charger-status pin) */
void hal_tone(int hz, int ms, int vol);      /* non-blocking, vol 0..10 */

/* ----------------------------------------------------------------- storage */
/* Files live under two virtual roots: "/sd" (SD card) and "/int" (internal flash). */
bool hal_sd_mount(void);                     /* (re)mount, true if card usable */
bool hal_sd_ok(void);                        /* SD card mounted and still present */
bool hal_int_ok(void);                       /* internal flash file system mounted */
const char *hal_fs_real(const char *vpath, char *buf, size_t n);   /* virtual -> real path */
bool hal_fs_usage(const char *mount, uint64_t *total, uint64_t *free_);   /* bytes; false if not mounted */
bool hal_cfg_load(void *buf, size_t n);      /* settings blob; false unless exactly n bytes are stored */
bool hal_cfg_save(const void *buf, size_t n);

/* -------------------------------------------------------------------- wifi */
typedef struct { char ssid[33]; int8_t rssi; uint8_t secure; } hal_ap_t;
enum { WIFI_OFF, WIFI_IDLE, WIFI_CONNECTING, WIFI_CONNECTED, WIFI_FAILED };
bool hal_wifi_set(bool on);                  /* radio on / off; false if it could not be started */
int  hal_wifi_scan(hal_ap_t *aps, int max);  /* blocking, -1 on error */
bool hal_wifi_join(const char *ssid, const char *pass);    /* async */
void hal_wifi_leave(void);                   /* disconnect, radio stays on */
int  hal_wifi_state(void);                   /* WIFI_* */
void hal_wifi_info(char *ssid, int sn, char *ip, int in, int *rssi);   /* current connection, "" if none */
void hal_ntp_start(void);                    /* async, sets the system clock */

/* ------------------------------------------------------------ bluetooth LE */
typedef struct { char name[24]; uint8_t addr[6]; int8_t rssi; } hal_btdev_t;
bool hal_bt_set(bool on, const char *name);  /* on = advertise device name */
int  hal_bt_scan(hal_btdev_t *devs, int max, int ms);      /* blocking, -1 on error */

/* Phone-app link: while Bluetooth is on, one GATT service can be exposed so the
 * official Meshtastic or MeshCore phone app connects to this device. The HAL
 * only moves opaque frames; the protocol modules in commons/mesh give them meaning.
 *   Meshtastic: a frame is one ToRadio (phone -> us) / FromRadio (us -> phone) protobuf.
 *   MeshCore:   a frame is one companion-protocol frame (Nordic UART style RX / TX). */
enum { BT_LINK_NONE, BT_LINK_MESHTASTIC, BT_LINK_MESHCORE };
bool hal_bt_link(int kind);                  /* BT_LINK_*: which service to expose; false if unsupported */
bool hal_bt_link_up(void);                   /* a phone is connected to the link service */
int  hal_bt_link_recv(uint8_t *buf, int max);            /* next frame from the phone, 0 if none */
bool hal_bt_link_send(const uint8_t *buf, int len);      /* queue a frame for the phone; false if full / no phone */

/* Pairing and the connected phone. A phone pairs by typing a 6-digit passkey that the
 * device shows; paired phones (bonds) are remembered across restarts. */
#define BT_FRAME_MAX 512                     /* largest link frame in either direction, bytes */
void     hal_bt_name(char *buf, int n);      /* name being advertised, "" while Bluetooth is off */
uint32_t hal_bt_passkey(void);               /* passkey to show while a phone is pairing, 0 = none */
bool     hal_bt_peer(char *addr, int n, bool *secure);   /* a phone is connected: its address as text
                                                          * (addr may be NULL), link encrypted or not */
int      hal_bt_bonds(void);                 /* paired phones remembered, -1 = unknown (Bluetooth off) */
void     hal_bt_forget(void);                /* forget every paired phone and drop the connection */
void     hal_bt_battery(int pct);            /* level 0..100 reported by the Battery Service */

/* ------------------------------------------------------------- USB drive */
/* Share the SD card with a computer as a USB mass-storage drive. While it is
 * shared the firmware must not touch /sd (hal_sd_ok() is false). */
bool hal_usb_msc_start(void);                /* unmount /sd and expose the card; false if no card / unsupported */
void hal_usb_msc_stop(void);                 /* take the card back and remount /sd (may restart the device) */
bool hal_usb_msc_active(void);               /* the card is currently shared */
bool hal_usb_msc_ejected(void);              /* the computer ejected the drive: safe to stop */

/* --------------------------------------------------------------------- gps */
/* raw NMEA bytes */
void hal_gps_set(bool on);                   /* receiver on / off */
int  hal_gps_read(char *buf, int max);       /* bytes received since the last call, 0 if none */

/* -------------------------------------------------------------- LoRa radio */
/* SX1262. Packets are received in the background into a small queue. */
typedef struct {
    uint32_t freq_hz, bw_hz;                 /* bw: 62500, 125000, 250000, 500000 */
    uint8_t  sf, cr;                         /* spreading factor 5..12, coding rate 5..8 (4/5..4/8) */
    uint8_t  sync;                           /* LoRa sync word (0x12 private, 0x2B Meshtastic) */
    int8_t   power_dbm;                      /* -9..22 */
    uint16_t preamble;                       /* symbols */
} hal_lora_cfg_t;
int  hal_lora_sleep(void);                   /* radio off: 1 radio found + asleep, 0 not found */
bool hal_lora_start(const hal_lora_cfg_t *c);        /* configure + listen; false if there is no radio */
bool hal_lora_send(const uint8_t *buf, int len);     /* false if busy; returns to listening when done */
int  hal_lora_recv(uint8_t *buf, int max, int *rssi, int *snr_db);   /* packet length, 0 if none */
bool hal_lora_busy(void);                    /* transmitting, or a packet is arriving right now */

/* ---------------------------------------------------------------- identity */
void hal_entropy(uint8_t *buf, size_t n);     /* hardware entropy */
void hal_dev_mac(uint8_t mac[6]);            /* factory MAC address of the device */

#endif
