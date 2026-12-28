#pragma once
#include "core/bd.h"
#include "cwtty/training.h"
#include "cwtty/wordlists.h"
#include "cwtty/morse.h"
#include "cwtty/keyer.h"

typedef struct {
    settings_t c;
    stats_t stats;
    bool dirty;
    char transcript[4096];
} cw_session;

void cw_run(void);
int cw_dashboard(cw_session *s, int selected); /* flavour-specific launcher */
void cw_training(cw_session *s, bool sending);
void cw_receiver(cw_session *s, bool trx);
void cw_save_text(cw_session *s);
void cw_append(cw_session *s, const char *token, int row, int lines);
void cw_text(const cw_session *s, int row, int lines);
void cw_speaker(cw_session *s, const char *message);
void cw_center(int row, const char *text, int attr);
int cw_today(void);
void cw_save(cw_session *s);
bool cw_practice_tx(cw_session *s, bool trx);
