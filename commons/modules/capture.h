#pragma once
#include "core/bd.h"

/* Use a timestamp when available and never overwrite an earlier recording. */
bool capture_path(char *path, size_t size, const char *dir, const char *prefix, const char *ext);
