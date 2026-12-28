/* Keyboard decoding test: a model of LilyGO's keyboard firmware in both modes.
 *   gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -I. -Icommons -Iflavours/tdeck -o /tmp/kbd_test tools/kbd_test.c flavours/tdeck/kbd.c && /tmp/kbd_test */
#include <stdio.h>
#include <string.h>
#include "core/bd.h"
#include "flavours/tdeck/kbd.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static uint8_t st[5];
static uint32_t now;
static void key(int c, int r, int down) { if (down) st[c] |= (uint8_t)(1 << r); else st[c] &= (uint8_t)~(1 << r); }
static void poll_raw(int ms, int step) { for (int t = 0; t < ms; t += step) { now += (uint32_t)step; kbm_feed(st, now); } }
static int out[64], no;
static void drain(void) { int k; while ((k = kbm_pop()) && no < 64) out[no++] = k; }
static void tap(int c, int r) { key(c, r, 1); poll_raw(80, 10); key(c, r, 0); poll_raw(40, 10); drain(); }

int main(void)
{
    /* ---- raw mode keyboard ---- */
    kbm_reset(); no = 0; memset(st, 0, 5); now = 1000;
    poll_raw(100, 10);
    CHECK(kbm_mode() == KBM_PROBING);
    tap(1, 0);                                     /* e: a key outside column 0 settles it at once */
    CHECK(kbm_mode() == KBM_RAW); CHECK(no == 1 && out[0] == 'e');
    key(0, 3, 1); poll_raw(60, 10); CHECK(kbm_held('a') && !kbm_held('d'));
    key(0, 3, 0); key(1, 2, 1); poll_raw(60, 10); CHECK(!kbm_held('a') && kbm_held('d'));
    key(1, 2, 0); poll_raw(60, 10); CHECK(!kbm_held('d')); drain();
    no = 0; tap(0, 0); tap(0, 3); tap(0, 5);       /* q a space */
    CHECK(no == 3 && out[0] == 'q' && out[1] == 'a' && out[2] == ' ');
    no = 0; key(1, 6, 1); tap(2, 0); key(1, 6, 0); poll_raw(30, 10);          /* shift+r */
    CHECK(no == 1 && out[0] == 'R');
    no = 0; key(0, 2, 1); tap(0, 1); tap(0, 6); key(0, 2, 0); poll_raw(30, 10); /* sym+w = 1, sym+mic = 0 */
    CHECK(no == 2 && out[0] == '1' && out[1] == '0');
    no = 0; key(0, 6, 1); poll_raw(60, 10); CHECK(kbm_mod()); tap(1, 1); CHECK(no == 1 && out[0] == CHORD('s'));
    tap(0, 5); CHECK(no == 2 && out[1] == CHORD(' '));
    key(2, 3, 1); tap(4, 5); key(2, 3, 0);         /* mic+shift+m: a global action */
    CHECK(no == 3 && out[2] == CHORD('M'));
    key(0, 6, 0); poll_raw(30, 10); CHECK(!kbm_mod());
    no = 0; key(0, 6, 1); poll_raw(200, 10); key(0, 6, 0); poll_raw(30, 10); drain(); CHECK(no == 0);   /* mic alone: nothing */
    no = 0; tap(3, 3); tap(4, 3); CHECK(no == 2 && out[0] == 13 && out[1] == 8);
    no = 0; key(4, 3, 1); poll_raw(1000, 10); key(4, 3, 0); poll_raw(30, 10); drain();                  /* held backspace repeats */
    CHECK(no >= 6 && no <= 10); for (int i = 0; i < no; i++) CHECK(out[i] == 8);
    no = 0; key(3, 3, 1); poll_raw(1000, 10); key(3, 3, 0); poll_raw(30, 10); drain(); CHECK(no == 1);  /* enter does not */
    no = 0; key(0, 6, 1); key(1, 1, 1); poll_raw(1000, 10); key(1, 1, 0); key(0, 6, 0); poll_raw(30, 10); drain(); CHECK(no == 1);   /* chords do not repeat */

    /* raw keyboard whose first key ever is in column 0, polled fast and slowly */
    for (int step = 10; step <= 30; step += 10) {
        kbm_reset(); no = 0; memset(st, 0, 5);
        key(0, 3, 1); poll_raw(90, step); key(0, 3, 0); poll_raw(60, step); drain();
        CHECK(kbm_mode() == KBM_RAW); CHECK(no == 1 && out[0] == 'a');
    }

    /* ---- key mode keyboard (older firmware): one byte per press, padding 0xFF or 0x00 after it ---- */
    for (int pad = 0; pad < 2; pad++) {
        const char *text = "hello a q";
        kbm_reset(); no = 0; now = 5000;
        for (const char *p = text; *p; p++) {
            for (int i = 0; i < 12; i++) {             /* idle reads, then the character once */
                uint8_t b[5] = { 0, pad ? 0xFF : 0, pad ? 0xFF : 0, pad ? 0xFF : 0, pad ? 0xFF : 0 };
                if (i == 6) b[0] = (uint8_t)*p;
                now += 10;
                if (kbm_mode() == KBM_KEY) kbm_feed_key(b[0], now); else kbm_feed(b, now);
            }
            drain();
        }
        CHECK(kbm_mode() == KBM_KEY);
        CHECK(no == 9);
        for (int i = 0; i < no && i < 9; i++) CHECK(out[i] == text[i]);
        CHECK(!kbm_mod());
    }

    /* wrongly settled on key mode with a raw keyboard: a held key shows the same byte again and again -> switch */
    kbm_reset(); no = 0; now = 9000;
    { uint8_t b[5] = { 8, 0, 0, 0, 0 }, z[5] = { 0 }; kbm_feed(b, now); now += 300; kbm_feed(z, now); }   /* one slow sample: looks like a character */
    CHECK(kbm_mode() == KBM_KEY);
    for (int i = 0; i < 8; i++) { now += 10; kbm_feed_key(8, now); }
    CHECK(kbm_mode() == KBM_RAW);
    printf(fails ? "FAILED (%d)\n" : "kbd: all checks passed\n", fails);
    return fails != 0;
}
