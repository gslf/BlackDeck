#pragma once
#include "cw_audio.h"

/* Protect only the generator and decoder state. Never hold this lock
 * across a display update, input poll, file operation or I2S write. */
bool cw_stream_open(cw_tx *tx);
bool cw_stream_close(cw_tx *tx);
bool cw_stream_step(cw_tx *tx);
void cw_lock(cw_tx *tx);
void cw_unlock(cw_tx *tx);
