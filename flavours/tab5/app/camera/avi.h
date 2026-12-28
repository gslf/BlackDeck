#pragma once
#include "core/bd.h"

typedef struct {
    FILE *f;
    uint32_t started, frames, bytes;
} movie_t;
bool movie_start(movie_t *m, const char *path);
bool movie_add(movie_t *m, const uint8_t *jpeg, uint32_t size);
bool movie_finish(movie_t *m);
