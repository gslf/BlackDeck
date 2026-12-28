/* BlackDeck - script engine: bytecode emitters.
 *
 * Appends opcodes and operands to Vm.code, keeps the pc -> source line table
 * used for runtime error messages, and manages forward jumps.
 *
 * Forward jumps are patched through chains: while the target is not known,
 * the 16-bit operand of each jump holds the position of the previous jump
 * that goes to the same place (NOJ ends the chain). vm_patch() walks the
 * chain and writes the real address everywhere.
 *
 * After a compile error nothing is emitted any more.
 */
#include "vm/vm_i.h"

#define CODE_CAP0  1024                       /* first size of the bytecode buffer, bytes */
#define LINES_CAP0 256                        /* first size of the line table, entries */

/* Appends one byte to the bytecode, growing the buffer as needed. */
void vm_emit(Vm *c, int byte)
{
    if (c->failed)
        return;
    if (c->ncode >= c->capcode) {
        int ncap = c->capcode ? c->capcode * 2 : CODE_CAP0;
        if (ncap > SC_CODE_MAX)
            ncap = SC_CODE_MAX;
        uint8_t *nc = c->ncode < ncap ? realloc(c->code, (size_t)ncap) : NULL;
        if (!nc) {
            vm_c_err(c, c->ncode >= SC_CODE_MAX ? "program too large" : "out of memory");
            return;
        }
        c->code = nc;
        c->capcode = ncap;
    }
    c->code[c->ncode++] = (uint8_t)byte;
}

/* Appends an opcode and records the source line it belongs to (the line of
 * the token just consumed). The table gets a new entry only when the line
 * changes. */
NOINLINE void vm_emit_op(Vm *c, int op)
{
    if (c->failed)
        return;
    uint32_t line = (uint32_t)c->prevline;
    if (!c->nlines || c->lines[c->nlines - 1].line != line) {
        if (c->nlines >= c->caplines) {
            int ncap = c->caplines ? c->caplines * 2 : LINES_CAP0;
            Ln *nl = ncap <= SC_LINES_MAX ? realloc(c->lines, (size_t)ncap * sizeof(Ln)) : NULL;
            if (!nl) {
                vm_c_err(c, ncap > SC_LINES_MAX ? "program too large" : "out of memory");
                return;
            }
            c->lines = nl;
            c->caplines = ncap;
        }
        if (c->nlines && c->lines[c->nlines - 1].pc == c->ncode) {
            /* the last entry has no code yet: reuse it */
            c->lines[c->nlines - 1].line = line;
        } else {
            c->lines[c->nlines].pc = (uint16_t)c->ncode;
            c->lines[c->nlines].pad = 0;
            c->lines[c->nlines++].line = line;
        }
    }
    vm_emit(c, op);
}

/* Appends a 16-bit operand, low byte first. */
void vm_emit16(Vm *c, int v)
{
    vm_emit(c, v & 0xFF);
    vm_emit(c, (v >> 8) & 0xFF);
}

/* Appends an opcode with one 8-bit operand. */
void vm_emit_op8(Vm *c, int op, int a)
{
    vm_emit_op(c, op);
    vm_emit(c, a);
}

/* Appends a jump whose target is not known yet and adds it to `chain`.
 * Returns the position of its operand, which is the new head of the chain. */
NOINLINE int vm_emit_jump(Vm *c, int op, int chain)
{
    vm_emit_op(c, op);
    int pos = c->ncode;
    vm_emit16(c, chain);
    return c->failed ? NOJ : pos;
}

/* Points every jump of a chain at the current end of the code. */
NOINLINE void vm_patch(Vm *c, int chain)
{
    while (!c->failed && chain != NOJ && chain + 1 < c->ncode) {
        int nxt = rd16(c->code + chain);
        c->code[chain] = (uint8_t)(c->ncode & 0xFF);
        c->code[chain + 1] = (uint8_t)(c->ncode >> 8);
        chain = nxt;
    }
}

/* Appends a backward jump to `top` (the kind that polls the keyboard). */
void vm_emit_loop(Vm *c, int top)
{
    vm_emit_op(c, OP_LOOP);
    vm_emit16(c, top);
}

/* Appends the shortest instruction that pushes the integer `v`. */
NOINLINE void vm_emit_int(Vm *c, int32_t v)
{
    if (v >= -128 && v <= 127) {
        vm_emit_op8(c, OP_INT8, v & 0xFF);
    } else {
        vm_emit_op(c, OP_INT32);
        vm_emit16(c, (int)((uint32_t)v & 0xFFFF));
        vm_emit16(c, (int)((uint32_t)v >> 16));
    }
}
