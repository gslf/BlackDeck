#pragma once
/* BlackDeck subset of CWtty settings. No dependencies on desktop audio,
 * networking, credentials or filesystem paths. */
typedef struct {
    int wpm, farnsworth, tone_hz, keyer_mode, swap_paddles, rise_ms;
    int rx_freq, rx_bw, rx_sens, rx_afc, rx_wpm, rx_lock;
    int train_dir, train_content, train_charset, train_koch, train_group;
    int train_hint, train_strict, train_level;
} settings_t;
