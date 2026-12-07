/* BlackDeck - script engine: bytecode interpreter.
 *
 * A stack machine (the opcodes are listed in vm_i.h). The operand stack
 * also holds the local variables: a call frame is the slice of the stack
 * that starts at Vm.bp, with the arguments first and the other locals after
 * them. Vm.frames[] only keeps the return address and the caller's bp.
 *
 * The compiler guarantees that the stack never underflows and that operands
 * are in range, so the loop checks only what depends on run-time values:
 * types, indexes, stack and call depth limits.
 *
 * Integer arithmetic wraps around in 32 bits (done on unsigned values, as
 * signed overflow is undefined in C).
 */
#include "vm/vm_i.h"

/* Stops with a runtime error. */
#define FAIL(...) \
    do { \
        vm_rt_err(vm, __VA_ARGS__); \
        goto done; \
    } while (0)

/* Pushes a value, checking the stack limit. */
#define PUSH(v) \
    do { \
        if (vm->sp >= SC_STACK) \
            FAIL("stack overflow"); \
        st[vm->sp++] = (v); \
    } while (0)

/* Runs the compiled program from its first instruction until it ends or
 * stops: vm->stop then says why (ST_RUN = it reached its end), and for
 * ST_ERR the message is in vm->err and vm->pc0 is where it happened. */
void vm_run(Vm *vm)
{
    const uint8_t *code = vm->code, *ip = code;
    Val *st = vm->stack;
    vm->pollctr = SC_POLL_N;
    for (;;) {
        vm->pc0 = (int)(ip - code);
        switch (*ip++) {
        case OP_HALT:
            goto done;

        /* ---- constants and variables */
        case OP_NIL:
            PUSH(v_nil());
            break;
        case OP_INT8:
            PUSH(v_int((int8_t)*ip));
            ip++;
            break;
        case OP_INT32:
            PUSH(v_int((int32_t)((uint32_t)rd16(ip) | ((uint32_t)rd16(ip + 2) << 16))));
            ip += 4;
            break;
        case OP_STR:
            PUSH(v_obj(V_STR, vm->consts[rd16(ip)]));
            ip += 2;
            break;
        case OP_SYS:                          /* operand: SYS_ROWS or SYS_H */
            PUSH(v_int(*ip ? CON_ROWS(vm) : VIEW_H(vm)));
            ip++;
            break;
        case OP_POP:
            vm->sp--;
            break;
        case OP_DUP2:
            if (vm->sp + 2 > SC_STACK)
                FAIL("stack overflow");
            st[vm->sp] = st[vm->sp - 2];
            st[vm->sp + 1] = st[vm->sp - 1];
            vm->sp += 2;
            break;
        case OP_GETG:
            if (vm->globals[*ip].t == V_UNSET)
                FAIL("variable '%s' is not set", vm->gname[*ip]);
            PUSH(vm->globals[*ip]);
            ip++;
            break;
        case OP_SETG:
            vm->globals[*ip++] = st[--vm->sp];
            break;
        case OP_GETL:
            PUSH(st[vm->bp + *ip]);
            ip++;
            break;
        case OP_SETL:
            st[vm->bp + *ip++] = st[--vm->sp];
            break;

        /* ---- arithmetic */
        case OP_ADD: {                        /* numbers add; with a string on either side: concatenation */
            Val *a = &st[vm->sp - 2], *b = a + 1;
            if (a->t == V_INT && b->t == V_INT) {
                a->u.i = (int32_t)((uint32_t)a->u.i + (uint32_t)b->u.i);
            } else if (a->t == V_STR || b->t == V_STR) {
                Val r = vm_concat(vm, *a, *b);
                if (vm->stop)
                    goto done;
                *a = r;
            } else {
                FAIL("cannot add %s and %s", vm_type_name(a->t), vm_type_name(b->t));
            }
            vm->sp--;
            break;
        }
        case OP_SUB:
        case OP_MUL:
        case OP_DIV:
        case OP_MOD: {
            Val *a = &st[vm->sp - 2], *b = a + 1;
            int op = ip[-1];
            if (a->t != V_INT || b->t != V_INT) {
                FAIL("'%c' needs numbers, got %s and %s",
                     op == OP_SUB ? '-' : op == OP_MUL ? '*' : op == OP_DIV ? '/' : '%',
                     vm_type_name(a->t), vm_type_name(b->t));
            }
            int32_t x = a->u.i, y = b->u.i;
            if (op == OP_SUB)
                x = (int32_t)((uint32_t)x - (uint32_t)y);
            else if (op == OP_MUL)
                x = (int32_t)((uint32_t)x * (uint32_t)y);
            else if (y == 0)
                FAIL("division by zero");
            else if (y == -1)                 /* INT32_MIN / -1 would trap: negate by hand */
                x = op == OP_DIV ? (int32_t)(0u - (uint32_t)x) : 0;
            else
                x = op == OP_DIV ? x / y : x % y;
            a->u.i = x;
            vm->sp--;
            break;
        }
        case OP_NEG: {
            Val *a = &st[vm->sp - 1];
            if (a->t != V_INT)
                FAIL("'-' needs a number, got %s", vm_type_name(a->t));
            a->u.i = (int32_t)(0u - (uint32_t)a->u.i);
            break;
        }
        case OP_NOT:
            st[vm->sp - 1] = v_int(!truthy(st[vm->sp - 1]));
            break;

        /* ---- comparisons: the result is 1 or 0 */
        case OP_EQ:
            vm->sp--;
            st[vm->sp - 1] = v_int(vm_val_eq(vm, st[vm->sp - 1], st[vm->sp]));
            break;
        case OP_NE:
            vm->sp--;
            st[vm->sp - 1] = v_int(!vm_val_eq(vm, st[vm->sp - 1], st[vm->sp]));
            break;
        case OP_LT:
        case OP_LE:
        case OP_GT:
        case OP_GE: {                         /* two numbers, or two strings (byte order) */
            Val *a = &st[vm->sp - 2], *b = a + 1;
            int op = ip[-1], cmp;
            if (a->t == V_INT && b->t == V_INT) {
                cmp = a->u.i < b->u.i ? -1 : a->u.i > b->u.i;
            } else if (a->t == V_STR && b->t == V_STR) {
                uint32_t la = STRLEN(vm, a->u.o), lb = STRLEN(vm, b->u.o);
                cmp = memcmp(STRP(vm, a->u.o), STRP(vm, b->u.o), MIN(la, lb));
                if (!cmp)
                    cmp = la < lb ? -1 : la > lb;
            } else {
                FAIL("cannot compare %s with %s", vm_type_name(a->t), vm_type_name(b->t));
            }
            *a = v_int(op == OP_LT ? cmp < 0 : op == OP_LE ? cmp <= 0 : op == OP_GT ? cmp > 0 : cmp >= 0);
            vm->sp--;
            break;
        }

        /* ---- jumps and loops */
        case OP_JMP:
            ip = code + rd16(ip);
            break;
        case OP_LOOP:
            ip = code + rd16(ip);
            if (--vm->pollctr <= 0 && !vm_poll(vm))
                goto done;
            break;
        case OP_JMPF:
            if (truthy(st[--vm->sp]))
                ip += 2;
            else
                ip = code + rd16(ip);
            break;
        case OP_JAND:                         /* false: keep it as the result and skip the right side */
            if (truthy(st[vm->sp - 1])) {
                vm->sp--;
                ip += 2;
            } else {
                ip = code + rd16(ip);
            }
            break;
        case OP_JOR:                          /* true: keep it as the result and skip the right side */
            if (truthy(st[vm->sp - 1])) {
                ip = code + rd16(ip);
            } else {
                vm->sp--;
                ip += 2;
            }
            break;
        case OP_FORTEST: {                    /* v[0] = variable, v[1] = limit, v[2] = step */
            Val *v = &st[vm->sp - 3];
            if (v[0].t != V_INT || v[1].t != V_INT || v[2].t != V_INT)
                FAIL("'for' needs numbers");
            if (v[2].u.i == 0)
                FAIL("'for' step is 0");
            v[0] = v_int(v[2].u.i > 0 ? v[0].u.i <= v[1].u.i : v[0].u.i >= v[1].u.i);
            vm->sp -= 2;
            break;
        }
        case OP_FORSTEP: {                    /* v[0] = variable, v[1] = step */
            Val *v = &st[vm->sp - 2];
            if (v[0].t != V_INT || v[1].t != V_INT)
                FAIL("'for' needs numbers");
            int64_t nx = (int64_t)v[0].u.i + v[1].u.i;
            if (nx > INT32_MAX || nx < INT32_MIN) {       /* the variable would wrap: the loop ends */
                vm->sp -= 2;
                ip = code + rd16(ip);
            } else {
                v[0].u.i = (int32_t)nx;
                vm->sp--;
                ip += 2;
            }
            break;
        }

        /* ---- calls */
        case OP_CALL: {
            const Fn *f = &vm->fn[ip[0]];
            int argc = ip[1];
            ip += 2;
            if (argc != f->nparams)
                FAIL("%s() takes %d arguments, got %d", f->name, f->nparams, argc);
            if (vm->nframes >= SC_FRAMES)
                FAIL("stack overflow (calls nested too deep)");
            /* the other locals must fit, with 4 slots of headroom */
            if (vm->sp + f->nlocals - argc + 4 > SC_STACK)
                FAIL("stack overflow");
            vm->frames[vm->nframes].ret = (uint16_t)(ip - code);
            vm->frames[vm->nframes++].bp = (uint16_t)vm->bp;
            vm->bp = vm->sp - argc;           /* the arguments become the first locals */
            for (int i = argc; i < f->nlocals; i++)
                st[vm->sp++] = v_nil();
            ip = code + f->addr;
            if (--vm->pollctr <= 0 && !vm_poll(vm))
                goto done;
            break;
        }
        case OP_RET: {
            Val r = st[vm->sp - 1];
            if (!vm->nframes)                 /* return at the top level ends the program */
                goto done;
            vm->sp = vm->bp;                  /* drop the frame, leave the result */
            vm->nframes--;
            ip = code + vm->frames[vm->nframes].ret;
            vm->bp = vm->frames[vm->nframes].bp;
            st[vm->sp++] = r;
            break;
        }
        case OP_BUILTIN: {
            int id = ip[0], n = ip[1];
            ip += 2;
            Val r = vm_builtin(vm, id, &st[vm->sp - n], n);
            if (vm->stop)
                goto done;
            vm->sp -= n;
            PUSH(r);
            if (vm->pollctr <= 0 && !vm_poll(vm))         /* heavy builtins in straight-line code */
                goto done;
            break;
        }

        /* ---- arrays and indexing */
        case OP_ARRAY: {
            int n = rd16(ip);
            ip += 2;
            Val arr = vm_mk_arr(vm, n, v_nil());
            if (vm->stop)
                goto done;
            if (n)
                memcpy(BUFP(vm, ARRP(vm, arr.u.o)->buf), &st[vm->sp - n], (size_t)n * sizeof(Val));
            vm->sp -= n;
            PUSH(arr);
            break;
        }
        case OP_INDEX: {                      /* array element, or the byte of a string as a number */
            Val *a = &st[vm->sp - 2], *b = a + 1;
            if (a->t != V_ARR && a->t != V_STR)
                FAIL("cannot index %s", a->t == V_INT ? "a number" : "nil");
            if (b->t != V_INT)
                FAIL("index must be a number, not %s", vm_type_name(b->t));
            uint32_t len = BLK(vm, a->u.o)->aux;
            if (b->u.i < 0 || (uint32_t)b->u.i >= len)
                FAIL("index %d out of range (length %u)", (int)b->u.i, (unsigned)len);
            if (a->t == V_ARR)
                *a = BUFP(vm, ARRP(vm, a->u.o)->buf)[b->u.i];
            else
                *a = v_int((unsigned char)STRP(vm, a->u.o)[b->u.i]);
            vm->sp--;
            break;
        }
        case OP_SETINDEX: {                   /* a[0] = array, a[1] = index, a[2] = value */
            Val *a = &st[vm->sp - 3], *b = a + 1;
            if (a->t == V_STR)
                FAIL("strings cannot be changed in place");
            if (a->t != V_ARR)
                FAIL("cannot index %s", a->t == V_INT ? "a number" : "nil");
            if (b->t != V_INT)
                FAIL("index must be a number, not %s", vm_type_name(b->t));
            uint32_t len = BLK(vm, a->u.o)->aux;
            if (b->u.i < 0 || (uint32_t)b->u.i >= len)
                FAIL("index %d out of range (length %u)", (int)b->u.i, (unsigned)len);
            BUFP(vm, ARRP(vm, a->u.o)->buf)[b->u.i] = a[2];
            vm->sp -= 3;
            break;
        }

        case OP_RESERVE:
            for (int i = *ip++; i > 0; i--)
                PUSH(v_nil());
            break;
        default:
            FAIL("internal error: bad opcode");
        }
    }
done:;
}

/* Source line of the instruction that was being executed (for the runtime
 * error message). */
int vm_err_line(Vm *vm)
{
    int line = 0;
    for (int i = 0; i < vm->nlines && vm->lines[i].pc <= vm->pc0; i++)
        line = (int)vm->lines[i].line;
    return line;
}
