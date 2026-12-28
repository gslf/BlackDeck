/* BlackDeck - script engine for installable .bda apps (see docs/APPS.md). */
#ifndef SCRIPT_H
#define SCRIPT_H
#include "core/bd.h"

/* Header comments at the top of a .bda file:  # name: ...  # desc: ...
 * # author: ...  # version: ...   Missing fields are left empty. */
typedef struct { char name[28], desc[64], author[32], version[16]; } script_meta_t;
void script_meta_parse(const char *src, size_t len, script_meta_t *m);
bool script_meta_load(const char *vpath, script_meta_t *m);   /* reads the first 1 KB */

#endif
