/* BlackDeck - desktop simulator HAL: clock, display, input, power and storage.
 *
 * The PC stand-in for hal/esp. The "LCD" is a framebuffer in memory (shown by sim_window.c or
 * saved by the script command "shot"), input comes from the SDL window or from a script, and
 * the device's storage is a directory on the host. The fake radios are in sim_radio.c; see
 * sim_main.c for the command line and the environment variables.
 *
 * The USB drive is faked just enough to walk through its screens (environment variables):
 *   BD_USB_HOST_MS=n   a computer is plugged in n ms after the start (BD_CHARGING: from the start)
 *   BD_USB_MSC=1       sharing the SD card works (without it hal_usb_msc_start() fails)
 *   BD_USB_EJECT_MS=n  the computer ejects the drive n ms after sharing started; creating the
 *                      file <root>/usb_eject while it is shared does the same by hand */
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/sim/sim_i.h"

#define KEYQ_LEN 256                         /* key queue slots (one is always left free) */
#define PATH_BUF 600                         /* room for sim_root plus a file name */

uint16_t sim_lcd[LCD_W * LCD_H];
bool sim_lcd_dirty;
int  sim_ball_dx, sim_ball_dy;
bool sim_ball_pressed, sim_mod_held;
hal_touch_t sim_touch;
bool sim_tap;
bool sim_held[128];
int  sim_blits, sim_blit_px;

static uint32_t skip_ms;                     /* time skipped by hal_sleep() in a scripted run */
static bool usb_shared;                      /* the fake SD card is "shared with the computer" */
static uint32_t usb_shared_at;               /* hal_ms() when sharing started */
static int keyq[KEYQ_LEN], keyq_head, keyq_tail;         /* ring buffer: read at head, write at tail */

/* ------------------------------------------------------------ time, system */

/* Wall-clock milliseconds since the first call. */
uint32_t sim_real_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    static time_t s0;                         /* second of the first call */
    if (!s0)
        s0 = tv.tv_sec;
    return (uint32_t)((tv.tv_sec - s0) * 1000 + tv.tv_usec / 1000);
}

/* Milliseconds since start, as the firmware sees them: real time plus everything a scripted
 * run has slept through. */
uint32_t hal_ms(void)
{
    return sim_real_ms() + skip_ms;
}

/* Create the storage directories and, for an interactive run, the window. */
void hal_setup(void)
{
    char p[PATH_BUF];
    mkdir(sim_root, 0775);
    snprintf(p, sizeof p, "%s/sd", sim_root);
    mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/int", sim_root);
    mkdir(p, 0775);
    if (!sim_script)
        sim_window_open();
}

/* Wait ms milliseconds. A scripted run only advances the clock; an interactive run keeps
 * the window alive and really sleeps. */
void hal_sleep(int ms)
{
    if (ms <= 0)
        return;
    if (sim_script) {
        skip_ms += (uint32_t)ms;
        return;
    }
    sim_window_pump();
    usleep((useconds_t)ms * 1000);
}

/* No low-power mode on a PC: same as hal_sleep(). */
void hal_nap(int ms)
{
    hal_sleep(ms);
}

/* "Reboot": the simulator simply ends. */
void hal_restart(void)
{
    exit(0);
}

/* The CPU frequency cannot be changed here. */
void hal_cpu_mhz(int mhz)
{
    (void)mhz;
}

/* Multi-line hardware description for the system information screen. */
void hal_sysinfo(char *buf, int n)
{
    snprintf(buf, n,
             "Board: simulator\nCPU: host\nFlash: -\nHeap free: plenty\nPSRAM free: plenty\nLCD blits: %d",
             sim_blits);
}

/* ----------------------------------------------------------------- display */

/* Copy the rectangle x,y w*h of the framebuffer fb to the simulated panel. Unlike the real
 * HAL, a rectangle that is empty or off screen aborts the program: it is a bug in the caller. */
void hal_lcd_blit(int x, int y, int w, int h, const uint16_t *fb)
{
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > LCD_W || y + h > LCD_H) {
        fprintf(stderr, "sim: BAD BLIT %d,%d %dx%d\n", x, y, w, h);
        abort();
    }
    for (int r = y; r < y + h; r++)
        memcpy(sim_lcd + r * LCD_W + x, fb + r * LCD_W + x, (size_t)w * 2);
    sim_blits++;
    sim_blit_px += w * h;
    sim_lcd_dirty = true;
}

/* Orientation, inversion and colour order do not apply to the window. */
void hal_lcd_config(bool rot180, bool invert, bool bgr)
{
    (void)rot180;
    (void)invert;
    (void)bgr;
}

/* The window stays as it is when the firmware switches the screen off; just say so. */
void hal_lcd_sleep(bool sleep)
{
    if (sleep && !sim_script)
        fprintf(stderr, "sim: screen off (press a key)\n");
}

/* No backlight to dim. */
void hal_backlight(int level)
{
    (void)level;
}

/* No key backlight either. */
void hal_kbd_light(int level)
{
    (void)level;
}

/* ------------------------------------------------------------------- input */

/* Queue a key for hal_kbd_read(); dropped if the queue is full. */
void sim_key_push(int k)
{
    int next = (keyq_tail + 1) % KEYQ_LEN;
    if (next != keyq_head) {
        keyq[keyq_tail] = k;
        keyq_tail = next;
    }
}

/* True while queued keys are waiting to be read. */
bool sim_keys_pending(void)
{
    return keyq_head != keyq_tail;
}

/* Let the input source (script or window) run, then return the next queued key, 0 if none.
 * Besides ASCII and CHORD(c) the simulator also returns K_* codes directly. */
int hal_kbd_read(void)
{
    if (sim_script)
        sim_script_step();
    else
        sim_window_pump();
    if (keyq_head == keyq_tail)
        return 0;
    int k = keyq[keyq_head];
    keyq_head = (keyq_head + 1) % KEYQ_LEN;
    return k;
}

bool hal_kbd_held(int key)
{
    return key >= 0 && key < ARRAY_N(sim_held) && sim_held[key];
}

/* The simulated keyboard has no separate modifier key: chords come in as
 * CHORD(c). Only a script can hold "the modifier" down (modhold). */
bool hal_kbd_mod(void)
{
    return sim_mod_held;
}

bool hal_kbd_connected(void)
{
    return !BD_TOUCH_KEYS || !getenv("BD_NO_KEYBOARD");
}

/* One line for SETUP saying how the keyboard reports keys. */
const char *hal_kbd_mode(void)
{
    return hal_kbd_connected() ? "simulator: Ctrl is the modifier" : "disconnected";
}

/* Trackball steps since the last call and the state of its button. */
void hal_ball_read(int *dx, int *dy, bool *pressed)
{
    *dx = sim_ball_dx;
    *dy = sim_ball_dy;
    *pressed = sim_ball_pressed;
    sim_ball_dx = sim_ball_dy = 0;
}

/* Scripted taps last one poll. Two-finger samples persist until lifted. */
hal_touch_t hal_touch_read(void)
{
    hal_touch_t sample = sim_touch;
    if (sim_tap) {
        sim_touch.count = 0;
        sim_tap = false;
    }
    return sample;
}

/* Touch is always available here. */
void hal_touch_set(bool on)
{
    (void)on;
}

/* ------------------------------------------------------------ power, sound */

/* A battery that is always at 3.9 V. */
int hal_batt_mv(void)
{
    const char *e = getenv("BD_BATT_MV");     /* BD_BATT_MV=3550 simulates a low battery */
    return e ? atoi(e) : 3900;
}

/* BD_CHARGING=1 simulates a cable plugged into a computer from the start, BD_USB_HOST_MS=n one
 * plugged in n milliseconds later. */
bool hal_usb_power(void)
{
    const char *at = getenv("BD_USB_HOST_MS");
    if (getenv("BD_CHARGING"))
        return true;
    return at && hal_ms() >= (uint32_t)atoi(at);
}

/* The simulator is silent. */
void hal_tone(int hz, int ms, int vol)
{
    (void)hz;
    (void)ms;
    (void)vol;
}

/* ----------------------------------------------------------------- storage */

/* "Mounting" always works when there is a card. */
bool hal_sd_mount(void)
{
    return hal_sd_ok();
}

/* The SD card is present unless the environment variable SIM_NO_SD is set; it is out of
 * reach while it is shared as a USB drive. */
bool hal_sd_ok(void)
{
    return !getenv("SIM_NO_SD") && !usb_shared;
}

/* The internal flash is always there. */
bool hal_int_ok(void)
{
    return true;
}

/* Translate a virtual path ("/sd..." or "/int...") into a host path below sim_root, written
 * to buf (n bytes). Returns buf, or NULL if the path is not allowed or does not fit. */
const char *hal_fs_real(const char *vpath, char *buf, size_t n)
{
    if (vpath[0] != '/' || strstr(vpath, ".."))
        return NULL;
    if (strncmp(vpath, "/sd", 3) && strncmp(vpath, "/int", 4))
        return NULL;
    if (!strncmp(vpath, "/sd", 3) && !hal_sd_ok())
        return NULL;
    if ((size_t)snprintf(buf, n, "%s%s", sim_root, vpath) >= n)
        return NULL;
    return buf;
}

/* Made-up sizes: a 32 GB card and a 12 MB internal partition, both nearly empty. */
bool hal_fs_usage(const char *mount, uint64_t *total, uint64_t *free_)
{
    bool sd = !strcmp(mount, "/sd");
    if (sd && !hal_sd_ok())
        return false;
    *total = sd ? 32000000000ull : 12517376ull;
    *free_ = sd ? 31000000000ull : 12000000ull;
    return true;
}

/* Read the settings blob (exactly n bytes) from <root>/cfg.bin. */
bool hal_cfg_load(void *buf, size_t n)
{
    char p[PATH_BUF];
    snprintf(p, sizeof p, "%s/cfg.bin", sim_root);
    FILE *f = fopen(p, "rb");
    if (!f)
        return false;
    bool ok = fread(buf, 1, n, f) == n;
    fclose(f);
    return ok;
}

/* Write the settings blob to <root>/cfg.bin. */
bool hal_cfg_save(const void *buf, size_t n)
{
    char p[PATH_BUF];
    snprintf(p, sizeof p, "%s/cfg.bin", sim_root);
    FILE *f = fopen(p, "wb");
    if (!f)
        return false;
    bool ok = fwrite(buf, 1, n, f) == n;
    fclose(f);
    return ok;
}

/* --------------------------------------------------------------- USB drive */

/* Host path of the file whose presence means "the computer ejected the drive". */
static const char *usb_eject_file(void)
{
    static char p[PATH_BUF];
    snprintf(p, sizeof p, "%s/usb_eject", sim_root);
    return p;
}

/* "Share" the SD card: works only with BD_USB_MSC set and a card present. From then on
 * hal_sd_ok() is false, as on the device. */
bool hal_usb_msc_start(void)
{
    if (usb_shared)
        return true;
    if (!getenv("BD_USB_MSC") || !hal_sd_ok())
        return false;
    remove(usb_eject_file());                 /* a leftover from an earlier run must not count */
    usb_shared = true;
    usb_shared_at = hal_ms();
    return true;
}

/* Take the card back. */
void hal_usb_msc_stop(void)
{
    usb_shared = false;
}

/* True while the card is shared. */
bool hal_usb_msc_active(void)
{
    return usb_shared;
}

/* True once the pretend computer has ejected the drive: BD_USB_EJECT_MS after the start of
 * sharing, or as soon as the file <root>/usb_eject exists. */
bool hal_usb_msc_ejected(void)
{
    const char *after = getenv("BD_USB_EJECT_MS");
    if (!usb_shared)
        return false;
    if (after && hal_ms() - usb_shared_at >= (uint32_t)atoi(after))
        return true;
    return access(usb_eject_file(), F_OK) == 0;
}
