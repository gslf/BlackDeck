/* BlackDeck - script engine tests: the fuzzer.
 *
 * Runs mutated programs through the whole engine (compiler, VM, built-ins,
 * header parser) with random keys, looking for crashes, sanitizer reports,
 * hangs and "internal error" messages. The seeds are the programs of the
 * language suite plus the *.bda files of the directories on the command
 * line; the sequence is reproducible from the SEED argument. See
 * script_test.c for how to build and run.
 */
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#include "script_test.h"

#define CORPUS_MAX   256                      /* seed programs */
#define HANG_SECONDS 60                       /* a program running longer than this is a hang */

static uint32_t rs = 1;                       /* random generator state */
static char *corpus[CORPUS_MAX];              /* seed programs */
static size_t corpus_len[CORPUS_MAX];
static int ncorpus;
static char *cur;                             /* program being run, for on_alarm() */
static size_t curlen;
static const char *dump_path = "script-fuzz-last.bda";   /* in the current directory */

/* Next pseudo-random number (xorshift32). */
static uint32_t rnd(void)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return rs;
}

/* Adds a copy of p[0..n) to the seed programs. */
static void add_corpus(const char *p, size_t n)
{
    if (ncorpus >= CORPUS_MAX)
        return;
    corpus[ncorpus] = malloc(n + 1);
    memcpy(corpus[ncorpus], p, n);
    corpus_len[ncorpus++] = n;
}

/* A program hung (SIGALRM) or hit an internal error: saves it to
 * dump_path, so that it can be replayed with "run", and exits. */
static void on_alarm(int sig)
{
    (void)sig;
    FILE *f = fopen(dump_path, "wb");
    if (f) {
        fwrite(cur, 1, curlen, f);
        fclose(f);
    }
    fprintf(stderr, "HANG: program saved to %s\n", dump_path);
    _exit(3);
}

/* Pieces of the language that the mutator inserts. */
static const char *const dict[] = {
    "fn", "end", "if", "then", "elif", "else", "while", "do", "for", "to", "step", "break", "continue",
    "return", "local", "and", "or", "not", "nil", "(", ")", "[", "]", ",", "=", "==", "+", "-", "*", "/", "%",
    "+=", "\n", "\"", "'", "#", ";", "0", "1", "-1", "2147483647", "-2147483648", "0x7FFFFFFF", "100000", "65536",
    "x", "a", "i", "s", "f(", "print(", "key()", "input(", "array(", "push(", "pop(", "len(", "str(", "sub(", "find(",
    "chr(", "num(", "rect(", "line(", "circle(", "disc(", "text(", "screen(1)", "screen(0)", "cls()", "at(", "sleep(",
    "load(\"/sd/t.txt\")", "save(\"/sd/t.txt\",", "exit()", "W", "H", "COLS", "ROWS", "a[", "a[i]", "s + s", "[a, a]",
    "while 1", "for i = 0 to ", " step ", "fn g(a, b)", "g(g(1, 2), a)", "inkey()", "rnd(", "/ 0", "% 0", "* 100000",
};

/* Inserts t[0..cnt) at `pos` in the buffer b (n bytes used, `cap` in all);
 * nothing happens if it does not fit. Returns the new length. */
static size_t ins(char *b, size_t n, size_t cap, size_t pos, const char *t, size_t cnt)
{
    if (n + cnt > cap)
        return n;
    memmove(b + pos + cnt, b + pos, n - pos);
    memcpy(b + pos, t, cnt);
    return n + cnt;
}

/* Deletes up to `cnt` bytes at `pos`. Returns the new length. */
static size_t del(char *b, size_t n, size_t pos, size_t cnt)
{
    if (pos + cnt > n)
        cnt = n - pos;
    memmove(b + pos, b + pos + cnt, n - pos - cnt);
    return n - cnt;
}

/* Bounds of the line that contains `pos`: *a = its start, *e = the start
 * of the next line. */
static void line_at(const char *b, size_t n, size_t pos, size_t *a, size_t *e)
{
    *a = *e = pos;
    while (*a > 0 && b[*a - 1] != '\n')
        (*a)--;
    while (*e < n && b[*e] != '\n')
        (*e)++;
    if (*e < n)
        (*e)++;
}

/* True for a character that can be part of an identifier. */
static bool idc(int c)
{
    return is_id0(c) || is_dig(c);
}

/* Applies one to four random mutations to the program in b (n bytes used,
 * `cap` in all). Returns the new length. */
static size_t mutate(char *b, size_t n, size_t cap)
{
    static const char *const nums[] = { "0", "1", "-1", "2", "7", "255", "256", "4095", "4096", "65535", "65536",
                                        "100000", "1000000", "2147483647", "-2147483648", "(0 - 1)", "nil", "\"s\"",
                                        "[1]", "a", "x", "i" };
    static char tmp[512];
    int times = rnd() % 4 ? 1 : 1 + (int)(rnd() % 4);
    while (times--) {
        size_t pos = n ? rnd() % n : 0, cnt, a, e;
        switch (rnd() % 16) {
        case 0:                               /* flip a bit */
            if (n)
                b[pos] ^= (char)(1 << (rnd() % 8));
            break;
        case 1:                               /* random byte */
            if (n)
                b[pos] = (char)rnd();
            break;
        case 2:                               /* random character of the language */
            if (n)
                b[pos] = " \n()[],=+-*/%<>!\"'#;019azAZ_"[rnd() % 28];
            break;
        case 3:                               /* delete a few bytes */
            n = del(b, n, pos, 1 + rnd() % 12);
            break;
        case 4:                               /* duplicate a range */
            cnt = 1 + rnd() % 40;
            if (pos + cnt > n)
                cnt = n - pos;
            memcpy(tmp, b + pos, cnt);
            n = ins(b, n, cap, pos, tmp, cnt);
            break;
        case 5:                               /* truncate */
            if (rnd() % 4 == 0)
                n = pos;
            break;
        case 6:
        case 7: {                             /* insert a token */
            const char *t = dict[rnd() % (sizeof dict / sizeof dict[0])];
            n = ins(b, n, cap, pos, " ", 1);
            n = ins(b, n, cap, pos, t, strlen(t));
            break;
        }
        case 8: {                             /* splice a piece of another program */
            int o = (int)(rnd() % (uint32_t)ncorpus);
            size_t from = corpus_len[o] ? rnd() % corpus_len[o] : 0;
            cnt = rnd() % 200;
            if (from + cnt > corpus_len[o])
                cnt = corpus_len[o] - from;
            n = ins(b, n, cap, pos, corpus[o] + from, cnt);
            break;
        }
        case 9:                               /* delete a whole line */
            line_at(b, n, pos, &a, &e);
            n = del(b, n, a, e - a);
            break;
        case 10:                              /* duplicate a whole line somewhere else */
            line_at(b, n, pos, &a, &e);
            cnt = MIN(e - a, sizeof tmp);
            memcpy(tmp, b + a, cnt);
            line_at(b, n, n ? rnd() % n : 0, &a, &e);
            n = ins(b, n, cap, a, tmp, cnt);
            break;
        case 11:
        case 12: {                            /* replace a number with an interesting value */
            for (size_t k = 0; k < n && !is_dig((unsigned char)b[pos]); k++)
                pos = (pos + 1) % n;
            if (!n || !is_dig((unsigned char)b[pos]))
                break;
            while (pos > 0 && is_dig((unsigned char)b[pos - 1]))
                pos--;
            for (cnt = 0; pos + cnt < n && is_dig((unsigned char)b[pos + cnt]); cnt++)
                ;
            n = del(b, n, pos, cnt);
            const char *t = nums[rnd() % (sizeof nums / sizeof nums[0])];
            n = ins(b, n, cap, pos, t, strlen(t));
            break;
        }
        case 13: {                            /* swap an operator */
            static const char ops[] = "+-*/%<>";
            for (size_t k = 0; k < n && !strchr("+-*/%<>", b[pos]); k++)
                pos = (pos + 1) % n;
            if (n && b[pos] && strchr(ops, b[pos]))
                b[pos] = ops[rnd() % 7];
            break;
        }
        default: {                            /* replace one identifier with another from the program */
            size_t p2 = n ? rnd() % n : 0, c2;
            for (size_t k = 0; k < n && !is_id0((unsigned char)b[pos]); k++)
                pos = (pos + 1) % n;
            for (size_t k = 0; k < n && !is_id0((unsigned char)b[p2]); k++)
                p2 = (p2 + 1) % n;
            if (!n || !is_id0((unsigned char)b[pos]) || !is_id0((unsigned char)b[p2]))
                break;
            while (pos > 0 && idc((unsigned char)b[pos - 1]))
                pos--;
            while (p2 > 0 && idc((unsigned char)b[p2 - 1]))
                p2--;
            for (cnt = 0; pos + cnt < n && idc((unsigned char)b[pos + cnt]); cnt++)
                ;
            for (c2 = 0; p2 + c2 < n && idc((unsigned char)b[p2 + c2]); c2++)
                ;
            c2 = MIN(c2, sizeof tmp);
            memcpy(tmp, b + p2, c2);
            n = del(b, n, pos, cnt);
            n = ins(b, n, cap, pos, tmp, c2);
            break;
        }
        }
    }
    return n;
}

/* Loads the seed programs: the language suite, then every *.bda file (its
 * first 64 KB) of the given directories. `buf` is scratch space. */
static void load_corpus(int ndirs, char **dirs, char *buf, size_t bufsize)
{
    for (size_t i = 0; i < suite_n; i++)
        add_corpus(suite[i].src, strlen(suite[i].src));
    for (int d = 0; d < ndirs; d++) {
        DIR *dir = opendir(dirs[d]);
        struct dirent *de;
        while (dir && (de = readdir(dir))) {
            char path[600];
            size_t l = strlen(de->d_name);
            if (l < 5 || strcmp(de->d_name + l - 4, ".bda"))
                continue;
            snprintf(path, sizeof path, "%s/%s", dirs[d], de->d_name);
            FILE *f = fopen(path, "rb");
            if (!f)
                continue;
            size_t n = fread(buf, 1, bufsize / 2, f);
            fclose(f);
            add_corpus(buf, n);
        }
        if (dir)
            closedir(dir);
    }
}

/* Runs `iters` programs: first every seed as it is, then mutated seeds.
 * Each program gets random keys (sometimes with a stop key among them), a
 * random touch position, font and clock, and a small poll budget so that
 * endless loops end quickly; one in eight runs with a GC on every
 * allocation. Prints a summary and returns 0; failures abort the process. */
int run_fuzz(int iters, uint32_t seed, int ndirs, char **dirs)
{
    static char buf[1 << 17];
    unsigned ok = 0, cerr = 0, rerr = 0, aborted = 0;
    rs = seed ? seed : 1;
    load_corpus(ndirs, dirs, buf, sizeof buf);
    signal(SIGALRM, on_alarm);
    for (int it = 0; it < iters; it++) {
        int keys[24], nk = (int)(rnd() % 24);
        int o = (int)(rnd() % (uint32_t)ncorpus);
        size_t n = corpus_len[o];
        memcpy(buf, corpus[o], n);
        if (it >= ncorpus) {
            n = mutate(buf, n, sizeof buf - 1);
        } else {                              /* first pass: the seeds as they are */
            o = it;
            n = corpus_len[o];
            memcpy(buf, corpus[o], n);
        }
        for (int i = 0; i < nk; i++) {
            static const int special[] = { K_ENTER, K_BKSP, K_ESC, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_TOUCH,
                                           ' ', 'q', 'y', '1', '5', CHORD('s') };
            keys[i] = rnd() % 3 ? special[rnd() % 15] : 0x20 + (int)(rnd() % 95);
        }
        if (rnd() % 16 == 0 && nk)
            keys[rnd() % (uint32_t)nk] = rnd() & 1 ? K_QUIT : CHORD('q');
        in_tx = (int)(rnd() % 320);
        in_ty = (int)(rnd() % 240);
        gfx_set_font((int)(rnd() & 1));
        test_stress = rnd() % 8 == 0;
        test_budget = test_stress ? 6 : 40;
        t_ms = rnd();
        cur = buf;
        curlen = n;
        {                                     /* header parser on an exact-size copy: any over-read is caught */
            script_meta_t m;
            size_t hn = rnd() % 4 ? n : MIN(n, (size_t)1024);
            char *exact = malloc(hn ? hn : 1);
            memcpy(exact, buf, hn);
            script_meta_parse(exact, hn, &m);
            if (strlen(m.name) >= sizeof m.name || strlen(m.desc) >= sizeof m.desc)
                abort();
            free(exact);
        }
        alarm(HANG_SECONDS);
        exec(buf, n, keys, nk);
        alarm(0);
        if (strstr(t_msg, "internal error"))
            on_alarm(0);
        if (!test_ran)
            cerr++;
        else if (t_msg[0])
            rerr++;
        else if (test_stop == ST_RUN || test_stop == ST_EXIT)
            ok++;
        else
            aborted++;
        if ((it + 1) % 10000 == 0)
            fprintf(stderr, "  %d...\n", it + 1);
    }
    for (int i = 0; i < ncorpus; i++)
        free(corpus[i]);
    printf("fuzz: %d programs from %d seeds (seed %u): %u compile errors, %u runtime errors, %u ran to the end, "
           "%u stopped by keys/budget\n",
           iters, ncorpus, (unsigned)seed, cerr, rerr, ok, aborted);
    return 0;
}
