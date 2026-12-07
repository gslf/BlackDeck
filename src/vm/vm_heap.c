/* BlackDeck - script engine: heap allocator and garbage collector.
 *
 * All strings and arrays of a running app live in one arena (Vm.heap) and
 * are referred to by their byte offset, so the arena never has to move.
 * Offset 0 means "none": the first block starts at offset 8.
 *
 * The arena is a sequence of blocks, each with a Blk header. Memory is taken
 * from the never-used area at the end (the "bump area", from Vm.top) while it
 * lasts, then from an address-ordered free list that the collector rebuilds.
 * The collector is a non-moving mark-sweep; its roots are the operand stack,
 * the globals, the string literals and Vm.tmp[].
 */
#include "vm/vm_i.h"

static void gc(Vm *vm);

/* Finds `need` bytes (a multiple of 8, header included): first in the bump
 * area, then with a next-fit search of the free list. Returns the offset of
 * the block, with only its size set in the header, or 0 if nothing fits. */
static uint32_t h_take(Vm *vm, uint32_t need)
{
    if (vm->heap_size - vm->top >= need) {    /* bump area */
        uint32_t off = vm->top;
        vm->top += need;
        UNPOISON(vm->heap + off, need);
        BLK(vm, off)->sk = need;
        return off;
    }
    /* next-fit over the address-ordered free list: pass 0 starts after the
     * rover (where the last search ended), pass 1 starts again from the head */
    for (int pass = 0; pass < 2; pass++) {
        uint32_t prev = pass ? 0 : vm->rover;
        if (!pass && !prev)
            continue;
        uint32_t cur = prev ? BLK(vm, prev)->aux : vm->free_head;
        while (cur) {
            Blk *b = BLK(vm, cur);
            uint32_t sz = b->sk, nxt = b->aux;
            if (sz >= need) {
                if (sz - need >= sizeof(Blk)) {           /* split, the rest stays listed */
                    uint32_t rest = cur + need;
                    UNPOISON(vm->heap + rest, sizeof(Blk));
                    BLK(vm, rest)->sk = sz - need;
                    BLK(vm, rest)->aux = nxt;
                    nxt = rest;
                } else {
                    need = sz;
                }
                if (prev)
                    BLK(vm, prev)->aux = nxt;
                else
                    vm->free_head = nxt;
                vm->rover = prev;
                UNPOISON(vm->heap + cur, need);
                b->sk = need;
                return cur;
            }
            prev = cur;
            cur = nxt;
        }
    }
    return 0;
}

/* Allocates a block of the given kind (B_STR, B_ARR, B_BUF) with `payload`
 * bytes after the header, collecting garbage if needed. Returns its offset
 * (Blk.aux is 0, the payload is uninitialised) or 0 when the heap is full.
 * Any object the caller still needs must be reachable from a GC root. */
uint32_t vm_alloc(Vm *vm, uint32_t kind, uint32_t payload)
{
    if (payload > vm->heap_size)
        return 0;
    uint32_t need = (payload + (uint32_t)sizeof(Blk) + 7u) & ~7u;
    vm->pollctr -= (int)(need >> 10);         /* big allocations bring the next poll closer */
#ifdef SCRIPT_TEST
    if (vm->gc_stress)
        gc(vm);
#endif
    uint32_t off = h_take(vm, need);
    if (!off) {
        gc(vm);
        off = h_take(vm, need);
        if (!off)
            return 0;
    }
    BLK(vm, off)->sk |= kind;
    BLK(vm, off)->aux = 0;
    return off;
}

/* Marks the object a value refers to. Arrays are also queued for scanning. */
static void mark_val(Vm *vm, Val v)
{
    if (v.t == V_STR) {
        BLK(vm, v.u.o)->sk |= B_MARK;
    } else if (v.t == V_ARR) {
        Blk *b = BLK(vm, v.u.o);
        if (!(b->sk & B_MARK)) {              /* gray list instead of recursion */
            b->sk |= B_MARK;
            ARRP(vm, v.u.o)->gray = vm->gray;
            vm->gray = v.u.o;
        }
    }
}

/* Collects garbage: marks everything reachable from the roots, then sweeps
 * the arena and rebuilds the free list. */
static void gc(Vm *vm)
{
#ifdef SCRIPT_TEST
    vm->gc_runs++;
#endif
    /* mark */
    vm->gray = 0;
    for (int i = 0; i < vm->sp; i++)
        mark_val(vm, vm->stack[i]);
    for (int i = 0; i < vm->nglobals; i++)
        mark_val(vm, vm->globals[i]);
    for (int i = 0; i < vm->nconsts; i++)
        BLK(vm, vm->consts[i])->sk |= B_MARK;
    mark_val(vm, vm->tmp[0]);
    mark_val(vm, vm->tmp[1]);
    while (vm->gray) {
        uint32_t off = vm->gray;
        Arr *a = ARRP(vm, off);
        vm->gray = a->gray;
        if (a->buf) {
            uint32_t n = BLK(vm, off)->aux;
            Val *e = BUFP(vm, a->buf);
            BLK(vm, a->buf)->sk |= B_MARK;
            for (uint32_t i = 0; i < n; i++)
                mark_val(vm, e[i]);
        }
    }
    /* sweep: coalesce dead neighbours into an address-ordered free list.
     * `run` is the free block being extended (0 = the previous block is
     * alive), `link` is where the offset of the next free block goes and
     * `run_link` is the link that points to the current run. */
    uint32_t off = 8, run = 0, *link = &vm->free_head, *run_link = NULL;
    while (off < vm->top) {
        Blk *b = BLK(vm, off);
        uint32_t sz = BSIZE(b);
        if (b->sk & B_MARK) {
            b->sk &= ~(uint32_t)B_MARK;
            run = 0;
        } else if (run) {
            BLK(vm, run)->sk += sz;
        } else {
            run = off;
            b->sk = sz;
            run_link = link;
            *link = off;
            link = &b->aux;
        }
        off += sz;
    }
    *link = 0;
    if (run) {                                /* free tail goes back to the bump area */
        *run_link = 0;
        vm->top = run;
    }
    vm->rover = 0;
#ifdef SCRIPT_TEST
    if (!vm->gc_stress)
#endif
    if (vm->pollctr > 0)
        vm->pollctr = 0;                      /* a collection is slow: poll soon */
#ifdef SCRIPT_TEST
    for (uint32_t f = vm->free_head; f; f = BLK(vm, f)->aux)
        POISON(vm->heap + f + sizeof(Blk), BLK(vm, f)->sk - sizeof(Blk));
    POISON(vm->heap + vm->top, vm->heap_size - vm->top);
#endif
}

/* New string of `len` bytes (contents uninitialised, NUL-terminated).
 * Returns its offset, 0 = no memory. */
uint32_t vm_new_str(Vm *vm, uint32_t len)
{
    uint32_t off = vm_alloc(vm, B_STR, len + 1);
    if (!off)
        return 0;
    BLK(vm, off)->aux = len;
    STRP(vm, off)[len] = 0;
    return off;
}
