/* BlackDeck - input: keyboard chars, trackball (arrows, click, hold, chords),
 * touch taps, idle screen-off and global shortcuts.
 *
 * Everything the user does becomes a key code (the K_ enum in bd.h) in a small
 * queue, and in_get() is the one place apps read it from. in_get() is also
 * where the firmware "breathes": while it waits it flushes the screen, runs
 * the housekeeping (sys_tick), handles the global shortcuts and switches the
 * screen off after the idle timeout.
 *
 * Trackball: rolling gives arrow keys, a short click K_OK, a long press K_ESC,
 * and a key typed while it is held gives CHORD(key). The keyboard's modifier
 * key works the same way: chords while held, K_ESC after a long press alone. */
#include <ctype.h>
#include "core/bd.h"
#if BD_TOUCH_KEYS
#include "app/softkeys.h"
#endif
#include "hal/hal.h"
#include "core/sys_i.h"

#define KBD_READS_MAX   8                    /* keyboard characters taken per poll */
#define CLICK_MAX_MS    500                  /* a trackball press shorter than this is a click, longer is "back";
                                              * the modifier key alone means "back" from this long on */
#define BALL_STALE_MS   250                  /* partial movement older than this is forgotten */
#define TOUCH_GAP_MS    (BD_TOUCH_KEYS ? 32 : 120)                  /* a new tap needs this long without contact (debounce) */
#define SLEEP_NAP_MS    150                  /* poll period while the screen is off */
#define SLEEP_CPU_MHZ   80                   /* CPU clock while the screen is off */
#define WAIT_STEP_MS    (BD_TOUCH_KEYS ? 4 : 10)                   /* poll period of in_get() while nothing happens */
#define CLICK_HZ        2400                 /* key click tone */
#define CLICK_MS        4

int in_tx, in_ty;                            /* position of the last tap */

/* Key queue: a ring buffer, empty when head == tail. */
static int queue[32];
static uint8_t q_head, q_tail;

static uint32_t last_act;                    /* time of the last user activity (idle timeout) */
static uint32_t ball_t;                      /* when the trackball button went down */
static uint32_t move_t;                      /* when the trackball last moved */
static uint32_t touch_t;                     /* when the screen was last being touched */
static bool ball_down;                       /* trackball button currently held */
static bool chord_used;                      /* a key was typed during this press: no click on release */
static uint32_t mod_t;                       /* when the keyboard modifier key went down */
static bool mod_down;                        /* keyboard modifier key currently held */
static bool mod_used;                        /* a key was typed during this hold: no "back" on release */
static bool touch_was;                       /* the screen was touched at the previous poll */
#if BD_TOUCH_KEYS
static bool finger_down, wait_for_lift;
#endif
static bool screen_off;
static bool in_quick;                        /* the GO menu is open (it must not open itself again) */
static int accx, accy;                       /* trackball movement not yet turned into arrow keys */

/* Screen-off timeouts selectable in SETUP, in seconds; 0 = never. */
static const uint16_t idle_secs[] = { 0, 15, 30, 60, 120, 300, 600 };
const int n_idle = ARRAY_N(idle_secs);

/* Seconds of the timeout choice `idx` (cfg.idle_idx); out of range values are clamped. */
int idle_seconds(int idx)
{
    return idle_secs[CLAMP(idx, 0, n_idle - 1)];
}

/* Append a key to the queue. */
static void push(int k)
{
    uint8_t n = (uint8_t)((q_tail + 1) % ARRAY_N(queue));
    if (n == q_head)
        return;                              /* full: drop */
    queue[q_tail] = k;
    q_tail = n;
}

/* Take the oldest key from the queue, K_NONE if it is empty. */
static int pop(void)
{
    if (q_head == q_tail)
        return K_NONE;
    int k = queue[q_head];
    q_head = (uint8_t)((q_head + 1) % ARRAY_N(queue));
    return k;
}

/* True while the trackball button is held down. */
bool in_ball_held(void)
{
    return ball_down;
}

static hal_touch_t app_touch;

bool in_key_held(int key)
{
#if BD_TOUCH_KEYS
    if (softkeys_held(key)) return true;
#endif
    return hal_kbd_held(key);
}

int in_pad_contacts(int top, int bottom)
{
    int mask = 0;
    for (int i = 0; i < app_touch.count; ++i) {
        int x = i ? app_touch.x2 : app_touch.x;
        int y = i ? app_touch.y2 : app_touch.y;
        if (x >= 0 && x < LCD_W && y >= top && y < bottom)
            mask |= 1 << (x * 3 / LCD_W);
    }
    return mask;
}

/* Restart the idle timer, as if the user had just pressed something. */
void in_activity(void)
{
    last_act = hal_ms();
}

/* Maps defer a single-finger tap until release. Once a second finger
 * joins, neither finger can recenter the map as the gesture ends. */
static void poll_touch(int flags, uint32_t now)
{
    static bool pending_tap;
    static int span_sq;
#if BD_TOUCH_KEYS
    /* Detaching the keyboard must not leave the tablet with no input. */
    if (!cfg.touch_on && !hal_kbd_connected()) {
        cfg.touch_on = 1;
        hal_touch_set(true);
    }
#endif
    hal_touch_t t = cfg.touch_on ? hal_touch_read() : (hal_touch_t){ 0 };
#if BD_TOUCH_KEYS
    finger_down = t.count != 0;
    if (!finger_down)
        wait_for_lift = false;
    if (wait_for_lift)
        return;
    if (screen_off && finger_down) {
        wait_for_lift = true;
        push(K_ESC); /* swallowed by screen_sleep */
        return;
    }
    int key = K_NONE;
    if (softkeys_poll(t, flags, now, &key)) {
        app_touch.count = 0;
        pending_tap = touch_was = false;
        span_sq = 0;
        last_act = now;
        if (key)
            push(key);
        return;
    }
#endif
    app_touch = t;
    bool pinch = (flags & IN_PINCH) != 0;
    if (!pinch || !cfg.touch_on)
        pending_tap = false;
    if (!pinch || t.count < 2)
        span_sq = 0;
    if (!t.count) {
        if (pending_tap)
            push(K_TOUCH);
        pending_tap = touch_was = false;
        return;
    }
    if (pinch && t.count >= 2) {
        pending_tap = false;
        /* A change of roughly 40% in distance steps one zoom level.
         * Ignore nearly coincident contacts and rebase after each step. */
        if (t.span_sq >= 16 * 16) {
            if (!span_sq)
                span_sq = t.span_sq;
            else if (t.span_sq >= 2 * span_sq || 2 * t.span_sq <= span_sq) {
                push(t.span_sq > span_sq ? '+' : '-');
                span_sq = t.span_sq;
            }
        }
        last_act = now;
    } else if (!touch_was && now - touch_t > TOUCH_GAP_MS) {
        in_tx = t.x;
        in_ty = t.y;
        pending_tap = pinch;
        if (!pinch)
            push(K_TOUCH);
    }
    touch_t = now;
    touch_was = true;
}

/* Read the keyboard, the trackball and the touch screen once and queue the
 * resulting keys. */
static void poll(int flags)
{
    uint32_t now = hal_ms();
    int dx = 0, dy = 0, c;
    bool pressed = false;
    hal_ball_read(&dx, &dy, &pressed);

    /* keyboard */
    bool typed = false;
    for (int i = 0; i < KBD_READS_MAX && (c = hal_kbd_read()) != 0; i++) {
        typed = true;
        if (c >= 0x100) {                                 /* chords made by the keyboard, simulator shortcuts */
            push(c);
            continue;
        }
        if (c == '\n')
            c = K_ENTER;
        if (c == 0x7F)
            c = K_BKSP;
        if (c != K_BKSP && c != K_ENTER && c != K_TAB && c != K_ESC && (c < 0x20 || c > 0x7E))
            continue;                                     /* not a key we know */
        if (pressed || ball_down) {                       /* typed with the trackball held: a chord */
            push(CHORD(c));
            chord_used = true;
        } else {
            push(c);
        }
    }

    /* keyboard modifier key: held on its own for a while and released = "back" */
    bool mod = hal_kbd_mod();
    if (mod && !mod_down) {
        mod_down = true;
        mod_t = now;
        mod_used = false;
    }
    mod_used |= typed;                       /* includes a chord in the first sample of a press */
    if (!mod && mod_down) {
        mod_down = false;
        if (!mod_used && now - mod_t >= CLICK_MAX_MS)
            push(K_ESC);
        else if (!mod_used && (flags & IN_MIC_MENU))
            push(K_MENU);
    }

    /* trackball button */
    if (pressed && !ball_down) {
        ball_down = true;
        ball_t = now;
        chord_used = false;
    } else if (!pressed && ball_down) {
        ball_down = false;
        if (!chord_used)
            push(now - ball_t < CLICK_MAX_MS ? K_OK : K_ESC);
        accx = accy = 0;
        move_t = now;
    }

    /* trackball movement: every cfg.ball_sens steps make one arrow key */
    if (ball_down)
        dx = dy = 0;                                      /* the ball wobbles while clicked */
    if (dx || dy) {
        if (now - move_t > BALL_STALE_MS)
            accx = accy = 0;                              /* stale partial movement */
        move_t = now;
        accx += dx;
        accy += dy;
        int s = CLAMP(cfg.ball_sens, 1, 5);
        while (accx >= s) {
            push(K_RIGHT);
            accx -= s;
        }
        while (accx <= -s) {
            push(K_LEFT);
            accx += s;
        }
        while (accy >= s) {
            push(K_DOWN);
            accy -= s;
        }
        while (accy <= -s) {
            push(K_UP);
            accy += s;
        }
    }

    poll_touch(flags, now);

    if (q_head != q_tail || pressed)
        last_act = now;
}

/* Switch the screen off and stay here, at low power, until a key is pressed
 * or the trackball is clicked. Housekeeping keeps running (without drawing). */
static void screen_sleep(void)
{
#if BD_TOUCH_KEYS
    /* The finger choosing Screen off must lift before a tap can wake us. */
    wait_for_lift = finger_down;
    softkeys_close();
#endif
    screen_off = true;
    hal_backlight(0);
    hal_kbd_light(0);
    hal_lcd_sleep(true);
    hal_cpu_mhz(SLEEP_CPU_MHZ);
    for (;;) {                                /* everything pauses until a key or the ball */
        hal_nap(BD_TOUCH_KEYS ? 40 : SLEEP_NAP_MS);
        poll(0);
        sys_tick(false);
        if (q_head != q_tail || ball_down)
            break;
    }
    while (ball_down) {                       /* wait for the button to be released */
        hal_sleep(20);
        poll(0);
    }
    q_head = q_tail = 0;                      /* the waking input is swallowed */
    sys_wake();
}

/* Switch the screen back on: wake the panel, apply the settings again
 * (backlights, CPU clock...) and repaint everything. */
void sys_wake(void)
{
    screen_off = false;
    hal_lcd_sleep(false);
    cfg_apply();
    gfx_invalidate();
    gfx_flush();
    last_act = hal_ms();
}

/* Switch the screen off now (the "Screen off" action). Returns after the user woke it up. */
void in_screen_off(void)
{
    last_act = hal_ms();
    screen_sleep();
}

/* Flush the screen, then wait for the next key: at most timeout_ms
 * milliseconds, forever if negative, not at all if 0. Returns the key, K_NONE
 * on timeout, or K_QUIT as long as an app switch is pending.
 *
 * Global shortcuts are consumed here and never reach the app: CHORD(' ') opens
 * the GO menu and CHORD of an upper-case letter runs the action bound to that
 * letter in cfg.act_key. CHORD('q') is returned as K_ESC unless the script
 * interpreter requests the original chord to interrupt a running program. */
int in_get(int timeout_ms)
{
    return in_get_ex(timeout_ms, 0);
}

int in_get_ex(int timeout_ms, int flags)
{
    uint32_t t0 = hal_ms();
    gfx_flush();
    for (;;) {
        if (sys_pending())
            return K_QUIT;
        int k = pop();
        if (k == K_NONE) {
            poll(flags);
            k = pop();
        }
        if (k != K_NONE) {
            if (cfg.key_click)
                hal_tone(CLICK_HZ, CLICK_MS, CLAMP(cfg.volume, 0, 10));
            if ((k & K_CHORD) && k < 0x400) {             /* a chord, not a simulator key code */
                int c = k & 0xFF;
                if (c == ' ' && !in_quick && !(flags & IN_STREAM)) {
                    in_quick = true;
                    sys_quick_menu();
                    in_quick = false;
                    gfx_flush();
                    continue;
                }
                bool home = BD_CTRL_HOME && (flags & IN_HOME);
                if (c == 'q' && !home)
                    return flags & IN_KEEP_QUIT_CHORD ? k : K_ESC;
                if (home ? (c >= 'a' && c <= 'z') : (c >= 'A' && c <= 'Z')) {
                    int act = -1;
                    for (int i = 0; i < N_ACT; i++) {
                        if (cfg.act_key[i] == tolower(c))
                            act = i;
                    }
                    if (act >= 0 && (!(flags & IN_STREAM) || (act != ACT_SCREENOFF && act != ACT_SHOT))) {
                        sys_action(act);
                        gfx_flush();
                        continue;
                    }
                }
            }
            return k;
        }

        /* nothing to return yet: background work, idle timeout, then a short sleep */
        if (sys_tick(!(flags & IN_STREAM)))
            gfx_flush();
        /* read the clock after the tick: a dialog opened from it may have taken
         * keys (and time), and "now" must not be older than the last activity */
        uint32_t now = hal_ms();
        int idle = idle_seconds(cfg.idle_idx);
        if (!(flags & IN_STREAM) && idle && now - last_act > (uint32_t)idle * 1000u) {
            screen_sleep();
            continue;
        }
        if (timeout_ms >= 0 && now - t0 >= (uint32_t)timeout_ms)
            return K_NONE;
        int w = WAIT_STEP_MS;
        if (timeout_ms >= 0) {                /* do not sleep past the deadline */
            int left = timeout_ms - (int)(now - t0);
            if (left < w)
                w = left;
        }
        if (w > 0)
            hal_sleep(w);
    }
}
