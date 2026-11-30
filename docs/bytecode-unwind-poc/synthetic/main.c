/* Stage 0: bytecode-keyed unwinding with no CPython involved.
 *
 * A fake chain of "interpreter frames" (same field offsets as CPython 3.15's
 * _PyInterpreterFrame), fake bytecode, and a shim whose frame information
 * diverts the unwinder from the native stack onto the Python chain. */
#define _GNU_SOURCE
#include <execinfo.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct pyframe {
    void *f_executable;         /*  0 */
    struct pyframe *previous;   /*  8 */
    void *pad[5];               /* 16 */
    uint16_t *instr_ptr;        /* 56 */
    void *stackpointer;         /* 64 */
    uint16_t return_offset;     /* 72 */
    char owner;                 /* 74 */
};
_Static_assert(offsetof(struct pyframe, previous) == 8, "previous");
_Static_assert(offsetof(struct pyframe, instr_ptr) == 56, "instr_ptr");
_Static_assert(offsetof(struct pyframe, owner) == 74, "owner");
enum { OWNED_BY_THREAD = 0, OWNED_BY_INTERPRETER = 3 };

extern uint16_t pymod_code[], pybar_code[], pyfoo_code[];
extern uint16_t interp_trampoline[];
uint16_t interp_trampoline[4];  /* stands in for _Py_INTERPRETER_TRAMPOLINE_INSTRUCTIONS */
void shim_call(void (*fn)(void), struct pyframe *P);

static struct pyframe *push(struct pyframe *prev, uint16_t *ip, char owner,
                            struct pyframe *storage)
{
    /* Real frames live on the heap (the data stack); entry frames live on the C stack. */
    struct pyframe *f = storage ? storage : calloc(1, sizeof *f);
    f->previous = prev;
    f->instr_ptr = ip;
    f->owner = owner;
    return f;
}

__attribute__((noinline)) void c_function(void)
{
    void *pcs[64];
    int n = backtrace(pcs, 64);
    printf("glibc backtrace(): %d frames\n", n);
    for (int i = 0; i < n; i++) {
        printf("  #%d %p\n", i, pcs[i]);
    }
    fflush(stdout);
}

/* Mimic the native nesting: each "eval" owns an entry frame on its C stack. */
__attribute__((noinline)) static void inner_eval(struct pyframe *outer, int depth)
{
    struct pyframe entry = {0};
    struct pyframe *e = push(outer, interp_trampoline, OWNED_BY_INTERPRETER, &entry);
    struct pyframe *f = push(e, pybar_code + 5, OWNED_BY_THREAD, NULL);
    /* pybar calls pyfoo DEPTH times recursively, all inside one eval (no C stack used). */
    for (int i = 0; i < depth; i++) {
        f = push(f, pyfoo_code + 7 + (i == depth - 1 ? 2 : 0), OWNED_BY_THREAD, NULL);
    }
    shim_call(c_function, f);
}

__attribute__((noinline)) static void outer_eval(int depth)
{
    struct pyframe entry = {0};
    struct pyframe *e = push(NULL, interp_trampoline, OWNED_BY_INTERPRETER, &entry);
    struct pyframe *mod = push(e, pymod_code + 3, OWNED_BY_THREAD, NULL);
    inner_eval(mod, depth);
}

int main(int argc, char **argv)
{
    int depth = argc > 1 ? atoi(argv[1]) : 2;
    printf("pymod_code=%p pybar_code=%p pyfoo_code=%p\n",
           (void *)pymod_code, (void *)pybar_code, (void *)pyfoo_code);
    outer_eval(depth);
    return 0;
}
