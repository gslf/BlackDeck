/* BlackDeck - script engine internals, shared by the files in commons/vm/.
 *
 * One .bda file = one app (the language is described in docs/APPS.md). A
 * single-pass recursive-descent compiler turns the source into bytecode for a
 * small stack VM. Everything is defensive: the input is a user-supplied file
 * and must never crash or lock the device.
 *
 *   - values are 8 bytes: tag + int32 or an offset into the script heap
 *   - the heap is one malloc'd arena with a non-moving mark-sweep GC
 *   - operand stack, call frames, code size, symbols and parser recursion
 *     all have hard limits that end in a clean error with a line number
 *   - backward jumps and calls poll the keyboard: trackball+Q aborts
 *
 * How the module is split:
 *
 *   script.c      public entry points: header (meta) parser and script_run()
 *   vm_lexer.c    tokens, compile errors, token helpers used by the parser
 *   vm_emit.c     bytecode emitters, jump chains, pc -> line table
 *   vm_symbols.c  locals, globals, built-in constants, function table
 *   vm_expr.c     expression parser
 *   vm_stmt.c     statement parser and vm_compile()
 *   vm_heap.c     arena allocator and garbage collector
 *   vm_value.c    strings, arrays, conversions, runtime errors
 *   vm_run.c      the bytecode interpreter loop
 *   vm_console.c  text console and keyboard queue / abort polling
 *   vm_builtin.c  built-in function table, dispatcher, console/system built-ins
 *   vm_draw.c     pixel graphics built-ins
 *   vm_data.c     number, string and array built-ins
 *
 * The compiler and the VM share one state object (Vm). By convention the
 * compiler files call the pointer `c` and the runtime files call it `vm`.
 *
 * tools/vm/ holds a host test and fuzz harness that links these files built
 * with -DSCRIPT_TEST; the few hooks it needs are at the end of this header.
 */
#ifndef VM_I_H
#define VM_I_H

#include <stdarg.h>
#include <time.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "vm/script.h"

/* ----------------------------------------------------------------- limits */
#define SC_SRC_MAX   (256 * 1024)    /* source file, bytes */
#define SC_HEAP_MAX  (1024 * 1024)   /* script objects (strings, arrays), bytes */
#define SC_HEAP_MIN  (64 * 1024)     /* smallest heap worth running with */
#define SC_CODE_MAX  65535           /* bytecode bytes (16-bit jumps) */
#define SC_LINES_MAX 16384           /* pc -> line table entries */
#define SC_STACK     4096            /* operand stack slots */
#define SC_FRAMES    128             /* call depth */
#define SC_GLOBALS   256             /* global variables */
#define SC_FUNCS     128             /* script functions */
#define SC_CONSTS    512             /* distinct string literals */
#define SC_LOCALS    64              /* per function, hidden loop slots included */
#define SC_PARAMS    16              /* parameters of one function */
#define SC_ARGS      64              /* arguments in one call */
#define SC_LOOPS     16              /* loop nesting */
#define SC_DEPTH     64              /* parser recursion budget (C frames) */
#define SC_NAME      24              /* identifier bytes incl. NUL */
#define SC_ARR_MAX   (1 << 17)       /* array elements */
#define SC_ARR_LIT   1024            /* elements in one [ ... ] literal */
#define SC_KEYQ      16              /* keys buffered while the program is busy */
#define SC_POLL_N    256             /* backward jumps / calls between polls */
#define SC_POLL_MS   50              /* the keyboard is read at most this often */
#define NOJ          0xFFFF          /* end of a jump patch chain */
#define NOINLINE     __attribute__((noinline))   /* keeps the recursive parser frames small */

/* ----------------------------------------------------------------- values */

/* Value tags. V_UNSET marks a global that was never assigned (reading it is
 * a runtime error); it must stay below V_NIL, see vm_truthy(). */
enum { V_UNSET, V_NIL, V_INT, V_STR, V_ARR };

/* A script value: tag `t` plus an integer (V_INT) or the heap offset of the
 * object's block (V_STR, V_ARR). */
typedef struct {
    uint32_t t;
    union {
        int32_t i;
        uint32_t o;
    } u;
} Val;

/* ------------------------------------------------------------------- heap */

/* Heap block header. `sk` = size of the whole block in bytes (a multiple of
 * 8) | block kind | mark bit. `aux` = string/array length, buffer capacity,
 * or the offset of the next free block for a B_FREE block. */
typedef struct {
    uint32_t sk, aux;
} Blk;

/* Payload of a B_ARR block: offset of the element buffer (0 = empty array)
 * and the link used by the collector's gray list. */
typedef struct {
    uint32_t buf, gray;
} Arr;

/* Block kinds (low bits of Blk.sk) and the GC mark bit. */
enum { B_FREE, B_STR, B_ARR, B_BUF, B_MARK = 4 };

#define BLK(s, off)    ((Blk *)(void *)((s)->heap + (off)))       /* header of the block at `off` */
#define BSIZE(b)       ((b)->sk & ~7u)                            /* block size without kind/mark */
#define STRP(s, off)   ((char *)(BLK(s, off) + 1))                /* bytes of a string */
#define STRLEN(s, off) (BLK(s, off)->aux)                         /* length of a string */
#define ARRP(s, off)   ((Arr *)(void *)(BLK(s, off) + 1))         /* payload of an array */
#define BUFP(s, off)   ((Val *)(void *)(BLK(s, off) + 1))         /* elements of a buffer */

/* Why the program stopped (Vm.stop). ST_RUN = still running / ended by
 * itself, ST_EXIT = exit(), ST_ABORT = trackball+Q, ST_QUIT = K_QUIT from
 * the system, ST_ERR = runtime error (text in Vm.err). */
enum { ST_RUN, ST_EXIT, ST_ABORT, ST_QUIT, ST_ERR };

/* ----------------------------------------------------------------- tokens */

/* Token types. The keywords start at T_FN in the same order as the keyword
 * name table in vm_lexer.c. Keywords below T_AND start a statement or a
 * clause; from T_AND on they can appear inside an expression. */
enum {
    T_EOF, T_NL, T_INT, T_STR, T_ID, T_LP, T_RP, T_LB, T_RB, T_COMMA, T_ASSIGN,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PCT, T_EQ, T_NE, T_LT, T_LE, T_GT, T_GE,
    T_PLUSEQ, T_MINUSEQ, T_STAREQ, T_SLASHEQ, T_PCTEQ,
    T_FN, T_END, T_IF, T_THEN, T_ELIF, T_ELSE, T_WHILE, T_DO, T_FOR, T_TO, T_STEP,
    T_BREAK, T_CONTINUE, T_RETURN, T_LOCAL, T_AND, T_OR, T_NOT, T_NIL, T_TRUE, T_FALSE
};

/* Current token: type, source text (start/len; for T_STR the text between
 * the quotes), source line and the value of a number or character literal. */
typedef struct {
    int type, len, line;
    const char *start;
    int32_t ival;
} Tok;

/* --------------------------------------------------------------- bytecode */

/* Opcodes. Operands follow the opcode byte; 16-bit operands are little
 * endian. "a b -> c" shows the operand stack before and after.
 *
 *   OP_HALT                    end of the program
 *   OP_NIL            -> nil
 *   OP_INT8 i8        -> n     small integer
 *   OP_INT32 lo16 hi16 -> n
 *   OP_STR k16        -> s     string literal number k
 *   OP_SYS id8        -> n     value that depends on the screen mode (SYS_*)
 *   OP_POP          a ->
 *   OP_DUP2       a b -> a b a b
 *   OP_GETG g8 / OP_SETG g8    read / write a global
 *   OP_GETL l8 / OP_SETL l8    read / write a local slot of the current frame
 *   OP_ADD..OP_MOD, OP_NEG, OP_NOT, OP_EQ..OP_GE   arithmetic and comparisons
 *   OP_JMP a16                 jump
 *   OP_LOOP a16                backward jump (polls the keyboard)
 *   OP_JMPF a16     a ->       jump if a is false
 *   OP_JAND a16     a -> a     jump if a is false, else pop it ("and")
 *   OP_JOR a16      a -> a     jump if a is true, else pop it ("or")
 *   OP_FORTEST  v lim step -> bool   loop condition of a for
 *   OP_FORSTEP a16  v step -> v+step, or jump to a16 (both popped) on overflow
 *   OP_CALL f8 argc8           call script function f
 *   OP_RET          a ->       return a (at top level: end the program)
 *   OP_BUILTIN id8 argc8       call a built-in function
 *   OP_ARRAY n16    e1..en -> arr
 *   OP_INDEX        a i -> a[i]
 *   OP_SETINDEX     a i v ->   a[i] = v
 *   OP_RESERVE n8              push n nil slots (top-level locals)
 */
enum {
    OP_HALT, OP_NIL, OP_INT8, OP_INT32, OP_STR, OP_SYS, OP_POP, OP_DUP2,
    OP_GETG, OP_SETG, OP_GETL, OP_SETL,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_NEG, OP_NOT,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
    OP_JMP, OP_LOOP, OP_JMPF, OP_JAND, OP_JOR, OP_FORTEST, OP_FORSTEP,
    OP_CALL, OP_RET, OP_BUILTIN, OP_ARRAY, OP_INDEX, OP_SETINDEX, OP_RESERVE
};

/* Operand of OP_SYS: height of the drawing area in pixels / console rows. */
enum { SYS_H, SYS_ROWS };

/* One entry of the pc -> source line table (sorted by pc). */
typedef struct {
    uint16_t pc;
    uint16_t pad;
    uint32_t line;
} Ln;

/* A script function. */
typedef struct {
    char name[SC_NAME];
    uint16_t addr;                            /* entry point in the bytecode */
    int8_t nparams;                           /* -1 = called but not defined yet */
    uint8_t nlocals;                          /* frame slots, parameters included */
    int16_t call_argc;                        /* first forward call: argument count, -1 = none */
    uint32_t call_line;                       /* ... and its line, for the error message */
} Fn;

/* Names of the local slots of one scope; "" = hidden slot (for-loop limit/step). */
typedef struct {
    char name[SC_LOCALS][SC_NAME];
    int n;
} Scope;

/* An open loop while compiling: address of its top, and the heads of the
 * jump chains of its `break` and (for loops only) `continue` statements. */
typedef struct {
    uint16_t top, brk, cont;
    uint8_t is_for;
} Loop;

/* A call frame: return address and the caller's base pointer. */
typedef struct {
    uint16_t ret, bp;
} Frame;

/* What a name refers to. */
enum {
    R_LOCAL,                                  /* local slot `idx` */
    R_GLOBAL,                                 /* global `idx` */
    R_CONST,                                  /* built-in constant with the value `val` */
    R_SYS                                     /* built-in value read at run time, OP_SYS `idx` */
};
typedef struct {
    int kind, idx;
    int32_t val;
} Ref;

/* ------------------------------------------------------------------ state */

/* Everything about one running app: compiler state, heap, VM and console. */
typedef struct Vm {
    /* lexer / compiler */
    const char *p, *end;                      /* read position and end of the source */
    int line;                                 /* line of the read position */
    int prevline;                             /* line of the token before the current one */
    int paren, paren_line;                    /* open ( and [ count; line of the outermost one */
    int depth;                                /* parser recursion budget used, see vm_enter() */
    int blockdepth;                           /* nesting of if/while/for/fn bodies */
    Tok tok;                                  /* current token */
    bool failed;                              /* a compile error was reported */
    char cerr[100];                           /* its text */
    int cerr_line;                            /* and its line */
    uint8_t *code;                            /* bytecode (grows by doubling) */
    int ncode, capcode;
    Ln *lines;                                /* pc -> line table (grows by doubling) */
    int nlines, caplines;
    char gname[SC_GLOBALS][SC_NAME];          /* names of the globals */
    int nglobals;
    Fn fn[SC_FUNCS];
    int nfn;
    Scope scope[2];                           /* 0 = top level, 1 = current fn */
    int cur;                                  /* scope being compiled */
    Loop loop[SC_LOOPS];
    int nloop;
    uint32_t consts[SC_CONSTS];               /* heap offsets of the string literals */
    int nconsts;
    /* heap */
    uint8_t *heap;
    uint32_t heap_size;
    uint32_t top;                             /* start of the never-used (bump) area */
    uint32_t free_head;                       /* first block of the address-ordered free list */
    uint32_t rover;                           /* free block before the next-fit start, 0 = head */
    uint32_t gray;                            /* arrays marked but not scanned yet */
    Val tmp[2];                               /* extra GC roots */
    /* vm */
    Val *stack;                               /* operand stack, also holds the locals */
    int sp, bp, nframes;                      /* stack pointer, frame base, call depth */
    Frame frames[SC_FRAMES];
    Val globals[SC_GLOBALS];
    int stop;                                 /* ST_* */
    int pc0;                                  /* address of the instruction being executed */
    int pollctr;                              /* countdown to the next keyboard poll */
    char err[120];                            /* runtime error text */
    uint32_t last_poll;                       /* hal_ms() of the last keyboard read */
    int keyq[SC_KEYQ], kq_h, kq_n;            /* ring buffer of pending keys: head, count */
    /* console */
    int cx, cy, attr;                         /* cursor cell and text attribute (A_*) */
    bool full;                                /* screen(1): no title/hint bars */
    bool drew;                                /* something was shown since the last key */
    char title[32];                           /* app name in the title bar */
#ifdef SCRIPT_TEST
    bool gc_stress;                           /* collect on every allocation */
    long budget;                              /* polls left before a forced abort, 0 = no limit */
    unsigned gc_runs;                         /* collections so far */
#endif
} Vm;

/* --------------------------------------------------------- small helpers */

/* The nil value. */
static inline Val v_nil(void)
{
    Val v;
    v.t = V_NIL;
    v.u.i = 0;
    return v;
}

/* An integer value. */
static inline Val v_int(int32_t i)
{
    Val v;
    v.t = V_INT;
    v.u.i = i;
    return v;
}

/* A string or array value (`t` = V_STR / V_ARR) for the heap block at `off`. */
static inline Val v_obj(uint32_t t, uint32_t off)
{
    Val v;
    v.t = t;
    v.u.o = off;
    return v;
}

/* Script truth: nil (and unset) and the number 0 are false, the rest is true. */
static inline bool truthy(Val v)
{
    return !(v.t <= V_NIL || (v.t == V_INT && v.u.i == 0));
}

/* Reads a little-endian 16-bit bytecode operand. */
static inline int rd16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

/* True for a character that can start an identifier. */
static inline bool is_id0(int ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

/* True for a decimal digit. */
static inline bool is_dig(int ch)
{
    return ch >= '0' && ch <= '9';
}

/* Character meant by the escape \ch in a string or character literal. */
static inline int esc_char(int ch)
{
    return ch == 'n' ? '\n' : ch == 't' ? '\t' : ch == '0' ? 0 : ch;
}

/* v limited to lo..hi. */
static inline int clampi(int32_t v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : (int)v;
}

/* ------------------------------------------------------ vm_lexer.c */
void vm_c_err(Vm *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void vm_next(Vm *c);
const char *vm_tok_desc(Vm *c, char *buf, size_t n);
void vm_err_expected(Vm *c, const char *what);
bool vm_accept(Vm *c, int type);
bool vm_expect(Vm *c, int type, const char *what);
void vm_expect_end(Vm *c, const char *what, int line);
bool vm_take_name(Vm *c, char *name, const char *what);

/* ------------------------------------------------------- vm_emit.c */
void vm_emit(Vm *c, int byte);
void vm_emit_op(Vm *c, int op);
void vm_emit16(Vm *c, int v);
void vm_emit_op8(Vm *c, int op, int a);
int vm_emit_jump(Vm *c, int op, int chain);
void vm_patch(Vm *c, int chain);
void vm_emit_loop(Vm *c, int top);
void vm_emit_int(Vm *c, int32_t v);

/* ---------------------------------------------------- vm_symbols.c */
int vm_find_local(Vm *c, const char *name);
int vm_add_local(Vm *c, const char *name);
bool vm_is_const(const char *name);
Ref vm_resolve(Vm *c, const char *name);
void vm_emit_get(Vm *c, Ref r);
void vm_emit_set(Vm *c, Ref r);
bool vm_target(Vm *c, Ref *r, const char *what, bool declare);
int vm_find_builtin(const char *name);
int vm_find_fn(Vm *c, const char *name);

/* ------------------------------------------------------- vm_expr.c */

/* Binary operator precedences, lowest first. vm_expr(c, PREC_OR) parses a
 * whole expression. */
enum { PREC_OR = 1, PREC_AND, PREC_CMP, PREC_ADD, PREC_MUL };

bool vm_enter(Vm *c, int cost);
void vm_expr(Vm *c, int minp);
void vm_call(Vm *c, int bi, int fi);

/* ------------------------------------------------------- vm_stmt.c */
bool vm_compile(Vm *c, const char *src, size_t len);

/* ------------------------------------------------------- vm_heap.c */
uint32_t vm_alloc(Vm *vm, uint32_t kind, uint32_t payload);
uint32_t vm_new_str(Vm *vm, uint32_t len);

/* ------------------------------------------------------ vm_value.c */
void vm_rt_err(Vm *vm, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *vm_type_name(uint32_t t);
Val vm_mk_str(Vm *vm, const char *p, size_t len);
Val vm_mk_arr(Vm *vm, int32_t n, Val fill);
void vm_arr_push(Vm *vm, uint32_t off, Val v);
Val vm_to_str(Vm *vm, Val v);
Val vm_concat(Vm *vm, Val a, Val b);
bool vm_val_eq(Vm *vm, Val a, Val b);

/* -------------------------------------------------------- vm_run.c */
void vm_run(Vm *vm);
int vm_err_line(Vm *vm);

/* ---------------------------------------------------- vm_console.c */

/* Geometry of the app's part of the screen. Normally the first and the last
 * text row belong to the title and hint bars; after screen(1) the app owns
 * the whole display. */
#define CON_ROWS(s) ((s)->full ? ROWS : ROWS - 2)          /* console rows */
#define CON_ROW0(s) ((s)->full ? 0 : 1)                    /* screen row of console row 0 */
#define VIEW_Y0(s)  ((s)->full ? 0 : FH)                   /* screen y of the app's y = 0 */
#define VIEW_H(s)   ((s)->full ? LCD_H : LCD_H - 2 * FH)   /* height in pixels */

void vm_con_scroll(Vm *vm);
void vm_con_clear(Vm *vm);
void vm_con_cell(Vm *vm, int ch);
void vm_con_write(Vm *vm, const char *p, size_t n);
bool vm_take_key(Vm *vm, int k);
int vm_read_key(Vm *vm, bool block);
bool vm_poll(Vm *vm);

/* ------------------------------------- vm_builtin.c, vm_draw.c, vm_data.c */

/* Built-in function ids, in the order of vm_bi_tab[]. */
enum {
    BI_PRINT, BI_WRITE, BI_CLS, BI_AT, BI_COLOR, BI_INPUT, BI_KEY, BI_INKEY, BI_TX, BI_TY,
    BI_SCREEN, BI_RECT, BI_BOX, BI_PIX, BI_LINE, BI_CIRCLE, BI_DISC, BI_TEXT, BI_RGB,
    BI_SLEEP, BI_TICKS, BI_CLOCK, BI_AWAKE, BI_RND, BI_ABS, BI_MIN, BI_MAX,
    BI_LEN, BI_STR, BI_NUM, BI_CHR, BI_SUB, BI_FIND, BI_TYPE, BI_ARRAY, BI_PUSH, BI_POP,
    BI_LOAD, BI_SAVE, BI_BEEP, BI_EXIT,
    BI_COUNT
};

/* Name and accepted argument count of a built-in function. */
typedef struct {
    const char *name;
    uint8_t min, max;
} BuiltinInfo;
extern const BuiltinInfo vm_bi_tab[BI_COUNT];

/* Argument type checks for the built-in implementations. They expect the
 * locals `vm`, `id` (BI_*) and `a` (the arguments); on a mismatch they report
 * a runtime error and make the function return nil. */
#define ARG_CHECK(i, tag, what) \
    do { \
        if (a[i].t != (tag)) { \
            vm_rt_err(vm, "%s(): argument %d must be " what ", not %s", \
                      vm_bi_tab[id].name, (i) + 1, vm_type_name(a[i].t)); \
            return v_nil(); \
        } \
    } while (0)
#define ARG_INT(i) ARG_CHECK(i, V_INT, "a number")
#define ARG_STR(i) ARG_CHECK(i, V_STR, "a string")
#define ARG_ARR(i) ARG_CHECK(i, V_ARR, "an array")

Val vm_builtin(Vm *vm, int id, Val *a, int n);
Val vm_bi_draw(Vm *vm, int id, Val *a, int n);
Val vm_bi_data(Vm *vm, int id, Val *a, int n);

/* ------------------------------------------------------------- test hooks */

/* Host test harness only (tools/vm/script_test.c, built with -DSCRIPT_TEST).
 * The harness defines these; the engine reads the inputs when an app starts
 * and writes the outputs while it runs / when it ends. On top of this, the
 * heap poisons its free memory when the harness is built with AddressSanitizer. */
#ifdef SCRIPT_TEST
void test_out(const char *p, size_t n);       /* receives everything the app prints */
extern long test_budget;                      /* in: Vm.budget of the next run */
extern bool test_stress;                      /* in: Vm.gc_stress of the next run */
extern unsigned test_gc_runs;                 /* out: collections of the last run */
extern uintptr_t test_sp_lo, test_sp_hi;      /* out: C stack range used by the compiler */
extern bool test_ran;                         /* out: the program compiled and was started */
extern int test_stop;                         /* out: Vm.stop of the last run */
#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#define POISON(p, n)   ASAN_POISON_MEMORY_REGION(p, n)
#define UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION(p, n)
#endif
#endif
#ifndef POISON
#define POISON(p, n)   ((void)0)
#define UNPOISON(p, n) ((void)0)
#endif

#endif
