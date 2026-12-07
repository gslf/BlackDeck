/* BlackDeck - script engine tests: declarations shared by the files of the
 * test harness (script_test.c, script_suite.c, script_fuzz.c). */
#ifndef SCRIPT_TEST_H
#define SCRIPT_TEST_H

#include "vm/vm_i.h"

/* One program of the language suite. */
typedef struct {
    const char *name;                         /* shown when a check fails */
    const char *src;                          /* the program */
    const char *out;                          /* expected console output, NULL = not checked */
    const char *err;                          /* text the error message must contain, NULL = no error */
    const char *keys;                         /* keys the program receives, NULL = none */
} tcase;

/* script_suite.c */
extern const tcase suite[];
extern const size_t suite_n;
int run_suite(void);

/* script_fuzz.c */
int run_fuzz(int iters, uint32_t seed, int ndirs, char **dirs);

/* script_test.c: the fake device and the result of the last run */
extern uint32_t t_ms;                         /* fake clock: what hal_ms() returns next */
extern int t_keypos;                          /* how many of the scripted keys were consumed */
extern char t_out[1 << 16];                   /* everything the program printed */
extern char t_msg[600];                       /* text of the message box shown, "" = none */
void exec(const char *src, size_t len, const int *keys, int nkeys);

#endif
