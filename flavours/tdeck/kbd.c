/* BlackDeck - T-Deck keyboard decoding, see kbd.h. Matrix and layers are those of
 * LilyGO's Keyboard_ESP32C3 firmware: [column][row], bit `row` of byte `column`.
 *
 * In raw mode this file does what the keyboard MCU does in key mode: it turns
 * the matrix state into characters (base and sym layers, shift), adds
 * auto-repeat, and treats the microphone key as a modifier that produces
 * CHORD(key) codes.
 *
 * Telling the modes apart (the PROBING state): a 5-byte read from a key-mode
 * keyboard returns one character followed by padding, while a raw-mode
 * keyboard returns five matrix bytes with bit 7 always clear. The only
 * ambiguous answer is a single non-zero first byte with zeros after it: a
 * character, or a key of column 0 being held? It is kept as "tentative" until
 * the next reads settle it: a key that is held shows the same byte again, a
 * character is said only once. If the guess still turns out wrong,
 * kbm_feed_key() notices and switches to raw mode. */
#include "core/bd.h"
#include "flavours/tdeck/kbd.h"

#define KB_COLS 5
#define KB_ROWS 7

#define REPEAT_DELAY_MS  450                 /* a held key starts repeating after this... */
#define REPEAT_PERIOD_MS 70                  /* ...and then repeats this often */
#define TENT_HELD_MS     200  /* probing: same byte again within this = a held key (raw mode) */
#define SAME_GAP_MS      60                  /* key mode: identical bytes closer than this count as a run */
#define SAME_RUN_RAW     4                   /* a run this long can only be a raw matrix state */

/* Base layer. */
static const char keymap[KB_COLS][KB_ROWS] = {
    { 'q', 'w', 0, 'a', 0, ' ', 0 },         /* [0][2] sym  [0][4] alt  [0][6] microphone */
    { 'e', 's', 'd', 'p', 'x', 'z', 0 },     /* [1][6] left shift */
    { 'r', 'g', 't', 0, 'v', 'c', 'f' },     /* [2][3] right shift */
    { 'u', 'h', 'y', 13, 'b', 'n', 'j' },    /* [3][3] enter */
    { 'o', 'l', 'i', 8, '$', 'm', 'k' },     /* [4][3] backspace */
};
static const char keymap_sym[KB_COLS][KB_ROWS] = {   /* with sym held */
    { '#', '1', 0, '*', 0, 0, '0' },
    { '2', '4', '5', '@', '8', '7', 0 },
    { '3', '/', '(', 0, '?', '9', '6' },
    { '_', ':', ')', 0, '!', ',', ';' },
    { '+', '"', '-', 0, 0, '.', '\'' },
};

/* Is the key at column c, row r down in matrix state s? */
#define DOWN(s, c, r) (((s)[c] >> (r)) & 1)

static int mode;                             /* KBM_PROBING, KBM_RAW or KBM_KEY */
static uint8_t prev[KB_COLS];                /* last raw state */
static uint8_t tent[KB_COLS];                /* a first reading we are not sure about */
static bool have_tent;                       /* tent[] holds such a reading */
static uint32_t tent_ms;                     /* when it was taken */
static int rep_key;                          /* key being auto-repeated: (column << 4 | row) + 1, 0 = none */
static uint32_t rep_ms;                      /* when it repeats next */
static int same_n;                           /* identical key-mode bytes in a row */
static uint8_t same_c;                       /* the byte of that run */
static uint32_t same_ms;                     /* when it was last seen */

/* Queue of decoded keys: a ring buffer, empty when head == tail. */
#define QUEUE_N 16
static int queue[QUEUE_N], q_head, q_tail;

/* Queue a key; dropped if the queue is full. */
static void push(int k)
{
    int n = (q_tail + 1) % QUEUE_N;
    if (n != q_head) {
        queue[q_tail] = k;
        q_tail = n;
    }
}

/* Next decoded key (ASCII, 13 = enter, 8 = backspace, or CHORD(c)); 0 when there is none. */
int kbm_pop(void)
{
    if (q_head == q_tail)
        return 0;
    int k = queue[q_head];
    q_head = (q_head + 1) % QUEUE_N;
    return k;
}

/* The mode detected so far. */
int kbm_mode(void)
{
    return mode;
}

/* True while the microphone key is held as a modifier. Only raw mode can tell;
 * with sym held the key types '0' and is not a modifier. */
bool kbm_mod(void)
{
    return mode == KBM_RAW && DOWN(prev, 0, 6) && !DOWN(prev, 0, 2);
}

/* Classic keyboards report characters only, so they cannot sustain a glide. */
bool kbm_held(int key)
{
    if (mode != KBM_RAW || !key || kbm_mod() || DOWN(prev, 0, 2))
        return false;
    for (int c = 0; c < KB_COLS; c++)
        for (int r = 0; r < KB_ROWS; r++)
            if (keymap[c][r] == key && DOWN(prev, c, r))
                return true;
    return false;
}

/* Settle on key mode without probing (the HAL calls it when 5-byte reads fail). */
void kbm_force_key(void)
{
    mode = KBM_KEY;
    have_tent = false;
}

/* Back to the initial state: mode unknown, nothing held, queue empty. */
void kbm_reset(void)
{
    mode = KBM_PROBING;
    memset(prev, 0, KB_COLS);
    have_tent = false;
    rep_key = 0;
    same_n = 0;
    q_head = q_tail = 0;
}

/* raw state -> key events: queue a key for every matrix position that went
 * down since the previous state, and run the auto-repeat of the held key. */
static void raw(const uint8_t s[KB_COLS], uint32_t now)
{
    bool sym = DOWN(s, 0, 2);
    bool shift = DOWN(s, 1, 6) || DOWN(s, 2, 3);
    bool mic = DOWN(s, 0, 6) && !sym;         /* microphone as a modifier (sym + microphone types '0') */
    for (int c = 0; c < KB_COLS; c++) {
        for (int r = 0; r < KB_ROWS; r++) {
            if (!DOWN(s, c, r) || DOWN(prev, c, r))
                continue;                                               /* only keys that just went down */
            int k = sym && keymap_sym[c][r] ? keymap_sym[c][r] : keymap[c][r];
            if (!k)
                continue;                                               /* a modifier on its own */
            if (shift && k >= 'a' && k <= 'z')
                k -= 32;                                                /* to upper case */
            if (mic && !(c == 0 && r == 6)) {
                push(CHORD(k));
                rep_key = 0;
            } else {
                push(k);
                rep_key = k == 13 ? 0 : (c << 4 | r) + 1;               /* enter does not repeat */
                rep_ms = now + REPEAT_DELAY_MS;
            }
        }
    }
    if (rep_key) {                            /* a held key repeats, like on any keyboard */
        int c = (rep_key - 1) >> 4, r = (rep_key - 1) & 15;
        if (!DOWN(s, c, r) || mic) {
            rep_key = 0;
        } else if ((int32_t)(now - rep_ms) >= 0) {
            int k = sym && keymap_sym[c][r] ? keymap_sym[c][r] : keymap[c][r];
            if (shift && k >= 'a' && k <= 'z')
                k -= 32;
            if (k)
                push(k);
            rep_ms = now + REPEAT_PERIOD_MS;
        }
    }
    memcpy(prev, s, KB_COLS);
}

/* Hand over one 5-byte I2C read, taken at time `now` (ms). In raw mode it is a
 * matrix state; while probing it is also used to work out the mode (see the
 * file header). Ignored in key mode. */
void kbm_feed(const uint8_t b[KB_COLS], uint32_t now)
{
    if (mode == KBM_RAW) {
        if ((b[0] | b[1] | b[2] | b[3] | b[4]) & 0x80)
            return;  /* not a matrix state: a glitch, skip it */
        raw(b, now);
        return;
    }
    if (mode != KBM_PROBING)
        return;

    bool any = b[0] | b[1] | b[2] | b[3] | b[4];
    if ((b[1] | b[2] | b[3] | b[4]) & 0x80) {  /* padding after a single byte: key mode */
        mode = KBM_KEY;
        if (have_tent)
            push(tent[0]);
        if (b[0] && b[0] < 0x80)
            push(b[0]);
        have_tent = false;
    } else if (b[1] | b[2] | b[3] | b[4]) {  /* keys in columns 1..4: only raw mode says that */
        mode = KBM_RAW;
        have_tent = false;
        raw(b, now);
    } else if (have_tent) {
        if (any && b[0] == tent[0] && now - tent_ms < TENT_HELD_MS) {   /* still held */
            mode = KBM_RAW;
            have_tent = false;
            raw(b, now);
        } else if (!any) {                                              /* said once: a character */
            mode = KBM_KEY;
            push(tent[0]);
            have_tent = false;
        } else {  /* something else: wait for the next read */
            memcpy(tent, b, KB_COLS);
            tent_ms = now;
        }
    } else if (any) {                                                   /* only column 0: could be either */
        memcpy(tent, b, KB_COLS);
        tent_ms = now;
        have_tent = true;
    }
}

/* Hand over one 1-byte I2C read (key mode): a character, or 0 for "nothing". */
void kbm_feed_key(uint8_t c, uint32_t now)
{
    if (!c) {
        same_n = 0;
        return;
    }
    /* key mode never repeats a byte on its own: the same one many times in a row is a raw state */
    if (same_n && c == same_c && now - same_ms < SAME_GAP_MS) {
        if (++same_n >= SAME_RUN_RAW) {
            mode = KBM_RAW;
            memset(prev, 0, KB_COLS);
            same_n = 0;
            return;
        }
    } else {
        same_n = 1;
        same_c = c;
    }
    same_ms = now;
    if (same_n == 1 && c < 0x80)              /* only the first byte of a run is a key press */
        push(c);
}
