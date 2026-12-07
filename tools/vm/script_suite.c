/* BlackDeck - script engine tests: the language suite.
 *
 * A table of small programs with the output and/or the error message they
 * must produce, followed by checks that need generated sources: garbage
 * collection under load, the compiler's recursion and size limits, the
 * abort keys, binary junk and the header parser. See script_test.c for how
 * to build and run.
 */
#include "script_test.h"

/* ------------------------------------------------------------- suite */

/* Expected error message: "line <l>: <m>" (a substring match). */
#define ERR(l, m) "line " #l ": " m

/* Fields: name, source, expected output (NULL = not checked), expected
 * error message (NULL = no error must be shown), keys to press. In `keys`
 * \x01 stands for UP, \b for BKSP and \r for ENTER. */
const tcase suite[] = {
    { "arith", "print(1 + 2 * 3, \" \", (1 + 2) * 3, \" \", 7 / 2, \" \", -7 / 2, \" \", 7 % 3, \" \", -7 % 3)", "7 9 3 -3 1 -1\n" },
    { "wrap", "a = 2147483647\nprint(a + 1)\nprint(a * 2)\nprint(-a - 2)\nb = -a - 1\nprint(b / -1, \" \", b % -1, \" \", abs(b), \" \", -b)",
      "-2147483648\n-2\n2147483647\n-2147483648 0 -2147483648 -2147483648\n" },
    { "literals", "print(0x10, \" \", 'A', \" \", '\\n', \" \", 0xFFFFFFFF, \" \", -2147483648, \" \", true, false, nil)", "16 65 10 -1 -2147483648 10nil\n" },
    { "cmp", "print(1 < 2, 2 < 1, 1 <= 1, 2 >= 3, 1 == 1, 1 != 1, \"a\" < \"b\", \"ab\" < \"a\", \"a\" == \"a\", \"a\" == 1, nil == 0, nil == nil)", "101010101001\n" },
    { "logic", "print(1 and 2, \" \", 0 and 2, \" \", 0 or 3, \" \", nil or \"x\", \" \", not 0, not 5, \" \", not 1 == 2, \" \", 1 or 1 / 0)", "2 0 3 x 10 1 1\n" },
    { "prec", "print(2 + 3 * 4 - 10 / 5 % 3, \" \", 1 + 2 == 3 and 4 > 3, \" \", - -5, \" \", -(2 + 3) * 2)", "12 1 5 -10\n" },
    { "strings", "s = \"ab\" + \"cd\" + 5 + nil\nprint(s, len(s), s[0], \" \", sub(s, 1, 2), \"|\", sub(s, 4), \"|\", sub(s, 99), \"|\", sub(s, -3, 2))\n"
                 "print(find(s, \"cd\"), find(s, \"zz\"), find(s, \"b\", 2), \" \", str(42) + 1, \" \", num(\"42\") + 1, \" \", num(\" -7 \"), num(\"x\"), num(\"\"), num(\"12a\"))\n"
                 "print(chr(65) + chr(10) + \"\\t\\\"q\\\\\", len(chr(200)), len(chr(140)), \" \", num(\"99999999999\"), \" \", type(1), type(\"\"), type([]), type(nil))",
      "abcd5nil897 bc|5nil||ab\n2-1-1 421 43 -7nilnilnil\nA\n\t\"q\\23 2147483647 numberstringarraynil\n" },
    { "arrays", "a = [1, 2, [3, 4]]\npush(a, \"x\")\na[0] = a[0] + 10\na[2][1] += 5\nprint(a, \" \", len(a), \" \", a[2][1], \" \", pop(a), \" \", len(a))\n"
                "b = array(3)\nb[1] = 7\nc = array(2, \"z\")\nprint(b, c, [], a == a, a == [1], [\n 1,\n 2,\n])", "[11, 2, [...]] 4 9 x 3\n[0, 7, 0][z, z][]10[1, 2]\n" },
    { "compound", "x = 5\nx += 2\nx *= 3\nx -= 1\nx /= 4\nx %= 3\ns = \"a\"\ns += \"b\"\ns += 1\nprint(x, s)", "2ab1\n" },
    { "if", "fn t(x)\n if x < 0 then return \"neg\"\n elif x == 0 then return \"zero\"\n elif x < 10\n  return \"small\"\n else\n  return \"big\"\n end\nend\nprint(t(-1), t(0), t(5), t(50))\nif 1 then print(\"one\") end\nif 0 then print(\"no\") else print(\"else\") end", "negzerosmallbig\none\nelse\n" },
    { "while", "i = 0\ns = 0\nwhile 1\n i += 1\n if i > 10 then break end\n if i % 2 then continue end\n s += i\nend\nprint(s, \" \", i)\nwhile i > 0 do i -= 4 end\nprint(i)", "30 11\n-1\n" },
    { "for", "s = \"\"\nfor i = 1 to 5 do s += i end\nfor i = 5 to 1 step -2 do s += i end\nfor i = 3 to 1 do s += \"x\" end\nfor i = 0 to 9\n if i == 2 then continue end\n if i == 5 then break end\n s += i\nend\nprint(s, \" \", i)\n"
             "n = 0\nfor i = 2147483640 to 2147483647 do n += 1 end\nfor i = -2147483640 to -2147483648 step -3 do n += 1 end\nprint(n)\nfor i = 1 to 3 do for j = 1 to 3 do if j == 2 then break end\nwrite(i, j, \" \") end end\nprint()",
      "123455310134 5\n11\n11 21 31 \n" },
    { "fn", "fn fact(n)\n if n <= 1 then return 1 end\n return n * fact(n - 1)\nend\nfn fib(n)\n if n < 2 then return n end\n return fib(n - 1) + fib(n - 2)\nend\nfn noret() end\nprint(fact(10), \" \", fib(20), \" \", noret(), \" \", later(3))\nfn later(x) return x * 2 end", "3628800 6765 nil 6\n" },
    { "scope", "x = 1\nfn f(x)\n x = x + 1\n y = x\n local z = 5\n z += 1\n return z\nend\nprint(f(10), x, y)\nfn g()\n for i = 1 to 3 do end\n local x\n return x\nend\ni = 99\nprint(g(), i)\nlocal q = 3\nfn h() return q end\nq2 = h2()\nfn h2() return 1 end\nprint(q, q2)", "6111\nnil99\n31\n" },
    { "recursion-mutual", "fn ev(n) if n == 0 then return 1 end return od(n - 1) end\nfn od(n) if n == 0 then return 0 end return ev(n - 1) end\nprint(ev(100), od(100), ev(7))", "100\n" },
    { "namespaces", "len = 3\nkey = \"k\"\nprint(len(\"abcd\"), len, key)\nfn line2() return 1 end\nline = line2()\nprint(line)", "43k\n1\n" },
    { "consts", "print(UP, DOWN, LEFT, RIGHT, \" \", ENTER, BKSP, ESC, OK, \" \", W, \" \", H, \" \", COLS, \" \", ROWS, \" \", FW, FH)\nscreen(1)\nprint(H, \" \", ROWS)", "256257258259 13827260 320 216 53 18 612\n240 20\n" },
    { "semicolon", "a = 1; b = 2; print(a + b); if a then b = 5 end; print(b)", "3\n5\n" },
    { "comments", "# name: x\n\n  # c\na = 1 # trailing\nprint(a) # \"x\n#", "1\n" },
    { "keys", "a = key()\nb = key()\nc = inkey()\nd = inkey()\nprint(a, \" \", b, \" \", c, \" \", d)\nk = key()", "97 256 13 0\n", NULL, "a\x01\r" },
    { "input", "s = input(\"name? \")\nprint(\"hi \" + s)\nt = input()\nprint(t == nil)\nk = key()", "name? hi bo\n1\n", NULL, "bxz\b\bo\r" "q\x1b" },
    { "sleep-keys", "sleep(100)\nt = ticks()\nsleep(250)\nd = ticks() - t\nprint(d >= 250 and d < 300, key(), key())\nk = key()", "1120121\n", NULL, "xy" },
    { "poll-keys", "i = 0\nwhile i < 300000 do i += 1 end\nprint(key(), key(), inkey())\nk = key()", "979899\n", NULL, "abc" },
    { "file", "print(save(\"/sd/t.txt\", \"hello\" + 1), save(\"/nope\", 1), load(\"/nope\"))\ns = load(\"/sd/t.txt\")\nprint(s, len(s))\nk = key()", "10nil\nhello16\n" },
    { "gfx", "rect(-5, -5, 20, 20, HI)\nrect(300, 200, 5000, 5000, FG)\nbox(0, 0, W, H, DIM)\npix(-1, 0, 1)\npix(W - 1, H - 1, 1)\nline(-100, -100, 5000, 9000, FG)\ncircle(160, 100, 50, HI)\ndisc(0, 0, 3000, BG)\ndisc(100, 100, 0, 1)\ncircle(1, 1, -5, 1)\n"
             "text(-3, 5, \"clip\", FG)\ntext(310, 5, \"clipped\", FG, HI)\ntext(10, H - 3, 5, FG)\nrect(2147483647, 2147483647, 2147483647, 2147483647, 1)\nline(-2147483648, 2147483647, 2147483647, -2147483648, 1)\n"
             "screen(1)\nrect(0, 0, W, H, rgb(300, -5, 128))\ncircle(2147483647, -2147483648, 2147483647, 1)\nat(-5, 999)\ncolor(77)\nwrite(\"x\")\nscreen(0)\ncls()\nprint(rgb(255, 255, 255), \" \", rgb(0, 0, 0), \" \", clock(5) > 2000, clock(1) < 60)\nbeep(1, 99999)\nbeep(440, 0)\nawake()\nexit()",
      "x65535 0 11\n" },
    { "scroll", "for i = 1 to 100 do print(\"line \", i) end\nat(0, ROWS - 1)\nwrite(\"a\\n\\n\\n\\nb\")\ns = \"\"\nfor i = 1 to 2000 do s += \"0123456789\\n\" end\nprint(len(s))\nprint(s)\nt = array(3000, \"w\")\nprint(str(t) + str(t))\nexit()", NULL },
    { "utf8", "print(\"\xC3\xA8 \xE2\x96\x88 \xF0\x9F\x98\x80 \xFF\", chr(128), chr(255), len(\"\xC3\xA8\"))\nexit()", "\xC3\xA8 \xE2\x96\x88 \xF0\x9F\x98\x80 \xFF\xE2\x94\x80\xC3\xBF" "2\n" },
    { "exit", "print(1)\nexit()\nprint(2)", "1\n" },
    { "return-top", "print(1)\nreturn\nprint(2)", "1\n" },
    { "gc-graph", "a = []\nfor i = 1 to 2000 do push(a, [i, \"s\" + i, [a]]) end\nb = [a, a]\npush(a, b)\na[0] = a\nt = 0\nfor r = 1 to 30\n for i = 1 to 1999 do t += len(a[i][1]) + a[i][0] end\n junk = array(1000, \"x\" + r)\nend\nprint(t, \" \", len(a))", "60296700 2001\n" },
    { "str-many", "a = array(20000)\nfor i = 0 to 19999 do a[i] = \"k\" + i end\nn = 0\nfor r = 1 to 5\n for i = 0 to 19999 step 2 do a[i] = \"key-\" + (i + r) end\n for i = 0 to 19999 do n += len(a[i]) end\nend\nprint(n)", "694474\n" },
    /* ---- errors: must be clean, with the right line */
    { "e-div", "a = 1\nb = 0\n\nprint(a / b)", "", ERR(4, "division by zero") },
    { "e-mod", "print(1)\nprint(5 % (2 - 2))", "1\n", ERR(2, "division by zero") },
    { "e-unset", "x = 1\nprint(x + yy)", "", ERR(2, "variable 'yy' is not set") },
    { "e-type", "a = [1]\n\n\nb = a - 1", "", ERR(4, "'-' needs numbers, got array and number") },
    { "e-add", "a = [1] + 2", "", ERR(1, "cannot add array and number") },
    { "e-cmp", "print(1 < \"2\")", "", ERR(1, "cannot compare number with string") },
    { "e-index", "a = [1, 2]\nprint(a[1])\nprint(a[2])", "2\n", ERR(3, "index 2 out of range (length 2)") },
    { "e-index-neg", "s = \"abc\"\nprint(s[-1])", "", ERR(2, "index -1 out of range") },
    { "e-index-type", "x = 5\ny = x[0]", "", ERR(2, "cannot index a number") },
    { "e-str-set", "s = \"abc\"\ns[0] = 1", "", ERR(2, "strings cannot be changed") },
    { "e-recursion", "fn f(n)\n return f(n + 1)\nend\nprint(f(0))", "", ERR(2, "stack overflow") },
    { "e-stack", "fn f(a,b,c,d,e,f1,g,h)\n local x = [a,b,c,d,e,f1,g,h,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,f(a,b,c,d,e,f1,g,h)]\nend\nf(1,2,3,4,5,6,7,8)", "", ERR(2, "stack overflow") },
    { "e-oom", "s = \"x\"\nwhile 1\n s = s + s\nend", "", ERR(3, "out of memory") },
    { "e-oom-arr", "a = []\nwhile 1\n push(a, array(1000))\nend", "", ERR(3, "out of memory") },
    { "e-arr-size", "a = array(-1)", "", ERR(1, "array size -1 out of range") },
    { "e-arg-rt", "print(abs(\"x\"))", "", ERR(1, "abs(): argument 1 must be a number, not string") },
    { "e-pop", "a = []\npop(a)", "", ERR(2, "pop(): the array is empty") },
    { "e-for-type", "for i = 1 to \"x\" do end", "", ERR(1, "'for' needs numbers") },
    { "e-for-step", "for i = 1 to 5 step 0 do end", "", ERR(1, "'for' step is 0") },
    { "e-in-fn", "fn f(a)\n\n return a[5]\nend\n\nx = f([1])", "", ERR(3, "index 5 out of range") },
    /* compile errors */
    { "c-syntax", "a = 1\nb = = 2", "", ERR(2, "expected a value, found '='") },
    { "c-noend", "a = 1\nwhile a\n if a then\n  a = 0\n end\n", "", ERR(2, "'while' at line 2 has no 'end'") },
    { "c-extra-end", "a = 1\nend", "", ERR(2, "'end' without a matching block") },
    { "c-unknown-fn", "a = 1\n\nfoo(1)\n", "", ERR(3, "unknown function 'foo'") },
    { "c-argc", "fn f(a, b) end\nf(1)", "", ERR(2, "f() takes 2 arguments, got 1") },
    { "c-argc-fwd", "f(1)\n\nfn f(a, b) end", "", ERR(1, "f() takes 2 arguments, got 1") },
    { "c-argc-bi", "x = 1\nrect(1, 2)", "", ERR(2, "rect() takes 5 arguments, got 2") },
    { "c-paren", "a = (1 + 2\nb = 3\nif a then b = 1 end", "", ERR(2, "expected ')', found 'b' - bracket open since line 1") },
    { "c-paren-eof", "a = 1\nprint(a\n", "", ERR(2, "')' or ']' is missing") },
    { "c-paren-kw", "a = 1\nb = [1, 2\nif a then b = 1 end", "", ERR(2, "')' or ']' is missing") },
    { "oneline", "fn f(n) if n then return 1 end return 2 end\nfor i = 0 to 1 do if i then write(\"a\") else write(\"b\") end write(f(i)) end print()", "b2a1\n" },
    { "c-string", "a = 1\nb = \"abc\nc = 2", "", ERR(2, "string without closing \"") },
    { "c-const", "a = 1\nW = 5", "", ERR(2, "'W' is a built-in constant") },
    { "c-break", "break", "", ERR(1, "'break' outside a loop") },
    { "c-eq", "if a = 1 then end", "", ERR(1, "unexpected '=' (use == to compare)") },
    { "c-fn-nested", "if 1 then\nfn f() end\nend", "", ERR(2, "fn must be at the top level") },
    { "c-fn-dup", "fn f() end\nfn f() end", "", ERR(2, "function 'f' defined twice") },
    { "c-fn-builtin", "fn print(x) end", "", ERR(1, "'print' is a built-in function") },
    { "c-char", "a = 'ab'", "", ERR(1, "bad character literal") },
    { "c-num", "a = 99999999999", "", ERR(1, "number too large") },
    { "c-stmt", "5 + 5", "", ERR(1, "expected a statement, found '5'") },
    { "c-junk", "a = 1 2", "", ERR(1, "expected end of line, found '2'") },
    { "c-badchar", "a = 1 $ 2", "", ERR(1, "unexpected character '$'") },
};
const size_t suite_n = sizeof suite / sizeof suite[0];

/* ---------------------------------------------------------- checking */

static int fails;                             /* failed checks so far */

/* Records the result of one check; a failure is printed with its detail. */
static void check(const char *name, bool ok, const char *detail)
{
    if (!ok) {
        fails++;
        printf("FAIL %-18s %s\n", name, detail);
    }
}

/* Runs every program of the table twice: normally, and with a garbage
 * collection forced on every allocation (which finds missing GC roots).
 * The heaviest programs are skipped in the second mode. */
static void run_table(void)
{
    int keybuf[64];
    char d[900];
    for (size_t i = 0; i < suite_n; i++) {
        const tcase *t = &suite[i];
        for (int stress = 0; stress < 2; stress++) {
            if (stress && (!strcmp(t->name, "str-many") || !strcmp(t->name, "gc-graph") ||
                           !strncmp(t->name, "e-oom", 5) || !strcmp(t->name, "scroll")))
                continue;
            int nk = 0;
            for (const char *k = t->keys; k && *k && nk < 64; k++)
                keybuf[nk++] = *k == 1 ? K_UP : *k == '\b' ? K_BKSP : *k == '\r' ? K_ENTER : *k;
            test_stress = stress;
            test_budget = 0;
            t_ms = 1000;
            exec(t->src, strlen(t->src), keybuf, nk);
            if (t->out) {
                snprintf(d, sizeof d, "[stress=%d] output:\n%.300s\n--- expected:\n%.300s", stress, t_out, t->out);
                check(t->name, !strcmp(t_out, t->out), d);
            }
            snprintf(d, sizeof d, "[stress=%d] message: '%.200s' expected: '%.200s'", stress, t_msg,
                     t->err ? t->err : "");
            check(t->name, t->err ? strstr(t_msg, t->err) != NULL : !t_msg[0], d);
        }
    }
    test_stress = false;
}

/* GC: millions of temporary strings inside the 1 MB heap. */
static void test_gc_load(void)
{
    static const char gcsrc[] = "s = \"\"\nn = 0\nfor i = 1 to 3000000\n s = \"item \" + i + \"/\" + (i * 7)\n"
                                " n += len(s)\nend\nprint(n, \" \", s)";
    char d[900];
    exec(gcsrc, sizeof gcsrc - 1, NULL, 0);
    snprintf(d, sizeof d, "out '%.100s' msg '%.100s' gc runs %u", t_out, t_msg, test_gc_runs);
    check("gc-millions", !strcmp(t_out, "60301598 item 3000000/21000000\n") && test_gc_runs > 50, d);
    printf("gc-millions: 9M temporary strings, %u collections\n", test_gc_runs);
}

/* Source "x = " + n times `open` + `mid` + n times `close` (malloc'd). */
static char *deep(const char *open, const char *mid, const char *close, int n)
{
    size_t lo = strlen(open), lm = strlen(mid), lc = strlen(close);
    char *b = malloc(n * (lo + lc) + lm + 16), *p = b;
    memcpy(p, "x = ", 4);
    p += 4;
    for (int i = 0; i < n; i++) {
        memcpy(p, open, lo);
        p += lo;
    }
    memcpy(p, mid, lm);
    p += lm;
    for (int i = 0; i < n; i++) {
        memcpy(p, close, lc);
        p += lc;
    }
    *p = 0;
    return b;
}

/* Compiler recursion is bounded: deeply nested expressions are a clean
 * error. Also prints how much C stack the compiler used (meaningful only
 * in a build without AddressSanitizer, which moves locals off the stack). */
static void test_deep_expr(void)
{
    static const struct {
        const char *o, *m, *c;                /* opening text, innermost text, closing text */
        int n;                                /* nesting depth */
        bool ok;                              /* must compile and run */
    } dp[] = {
        { "(", "1", ")", 20, true }, { "(", "1", ")", 5000, false }, { "[", "1", "]", 5000, false },
        { "-", "1", "", 5000, false }, { "not ", "1", "", 5000, false }, { "f(", "1", ")", 5000, false },
        { "1 + (2 * (3 - (4 or (5 and (6 == ", "1", "))))))", 2000, false }, { "a[", "0", "]", 5000, false },
    };
    char d[900];
    for (size_t i = 0; i < sizeof dp / sizeof dp[0]; i++) {
        char *src = deep(dp[i].o, dp[i].m, dp[i].c, dp[i].n);
        test_sp_lo = 0;
        exec(src, strlen(src), NULL, 0);
        snprintf(d, sizeof d, "deep '%s' x%d: msg '%.100s'", dp[i].o, dp[i].n, t_msg);
        check("deep-nesting", dp[i].ok ? !t_msg[0] : strstr(t_msg, "nesting too deep") != NULL, d);
        if (!dp[i].ok) {
            printf("deep '%s' x%d: clean error, compiler stack used %ld bytes\n", dp[i].o, dp[i].n,
                   (long)(test_sp_hi - test_sp_lo));
        }
        free(src);
    }
}

/* Deep block nesting, and the limits on globals, functions, string
 * constants, locals, code size, line table and array literals: each one
 * must end in its own error, at the right line. */
static void test_limits(void)
{
    char *b = malloc(64 * 5000), *p = b;
    for (int i = 0; i < 5000; i++)
        p += sprintf(p, "if 1 then\n");
    exec(b, (size_t)(p - b), NULL, 0);
    check("deep-blocks", strstr(t_msg, "nesting too deep") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 100; i++)
        p += sprintf(p, "while 1\n");
    exec(b, (size_t)(p - b), NULL, 0);
    check("deep-loops", strstr(t_msg, "too deep") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 300; i++)
        p += sprintf(p, "v%d = %d\n", i, i);
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-globals", strstr(t_msg, "line 257: too many variables") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 200; i++)
        p += sprintf(p, "fn f%d() end\n", i);
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-funcs", strstr(t_msg, "line 129: too many functions") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 600; i++)
        p += sprintf(p, "s = \"c%d\"\n", i);
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-consts", strstr(t_msg, "line 513: too many different strings") != NULL, t_msg);

    p = b + sprintf(b, "fn f()\n");
    for (int i = 0; i < 100; i++)
        p += sprintf(p, "local l%d = %d\n", i, i);
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-locals", strstr(t_msg, "line 66: too many local") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 9000; i++)
        p += sprintf(p, "x = 100000 + 100000 * 3\n");
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-code", strstr(t_msg, "program too large") != NULL, t_msg);

    p = b;
    for (int i = 0; i < 40000; i++)
        p += sprintf(p, "x=1\n");
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-lines", strstr(t_msg, "program too large") != NULL, t_msg);

    p = b + sprintf(b, "x = [");
    for (int i = 0; i < 2000; i++)
        p += sprintf(p, "%d,", i);
    p += sprintf(p, "]");
    exec(b, (size_t)(p - b), NULL, 0);
    check("lim-array-lit", strstr(t_msg, "array literal too long") != NULL, t_msg);
    free(b);
}

/* Abort: an endless loop ends on trackball+q, and at once on K_QUIT. */
static void test_abort(void)
{
    static const char loop[] = "print(\"go\")\nwhile 1 end";
    int kq[] = { 'a', CHORD('q') }, kk[] = { K_QUIT };
    exec(loop, sizeof loop - 1, kq, 2);
    check("abort-chord", !strcmp(t_out, "go\n") && !t_msg[0] && t_keypos == 2, "chord q");
    exec(loop, sizeof loop - 1, kk, 1);
    check("abort-quit", !strcmp(t_out, "go\n") && !t_msg[0] && t_keypos == 1, "K_QUIT");
    static const char rec[] = "fn f() g() end\nfn g() end\nwhile 1 do f() end";
    exec(rec, sizeof rec - 1, kk, 1);
    check("abort-calls", !t_msg[0] && t_keypos == 1, "K_QUIT in calls");
    static const char sl[] = "sleep(1000000)\nprint(1)";
    exec(sl, sizeof sl - 1, kq, 2);
    check("abort-sleep", !t_out[0] && !t_msg[0], "chord q in sleep");
}

/* Binary garbage and NUL bytes; an empty file. */
static void test_junk(void)
{
    char junk[512];
    for (int i = 0; i < 512; i++)
        junk[i] = (char)(i * 37);
    exec(junk, sizeof junk, NULL, 0);
    check("junk", t_msg[0] != 0, "binary junk must be a compile error");
    exec("", 0, NULL, 0);
    check("empty", !t_msg[0] && !t_out[0], "empty file");
}

/* Header comments: case, spacing, CRLF, unknown keys, end of the header. */
static void test_meta(void)
{
    script_meta_t m;
    static const char hdr[] = "# Name:  Dice \r\n#desc: Roll two dice\n\n#   AUTHOR : me\n# version:1.2\n"
                              "# other: x\nprint(1)\n# name: late";
    script_meta_parse(hdr, sizeof hdr - 1, &m);
    check("meta", !strcmp(m.name, "Dice") && !strcmp(m.desc, "Roll two dice") && !strcmp(m.author, "me") &&
                  !strcmp(m.version, "1.2"), m.name);
}

/* Runs the whole suite and prints a summary. Returns 0 if every check passed. */
int run_suite(void)
{
    run_table();
    test_gc_load();
    test_deep_expr();
    test_limits();
    test_abort();
    test_junk();
    test_meta();
    printf("%s: %zu programs (x2 with GC on every allocation), %d failed checks\n", fails ? "FAILED" : "ok",
           suite_n, fails);
    return fails != 0;
}
