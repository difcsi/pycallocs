/* void linkpy_transition(void (*thunk)(void *), void *env, struct _PyInterpreterFrame *P)
 *
 * Calls thunk(env).  Two descriptions of this one frame:
 *   .eh_frame    -- the truth.  Run-time unwinders (C++ exceptions,
 *                   backtrace()) pass through to the native caller as usual.
 *   .debug_frame -- the Python view, which debuggers prefer: while the call
 *                   is in progress the "caller" is P's bytecode position. */
#include "cfi_gen.inc"   /* PY_SHIM_RAW */
    .text
    .globl linkpy_transition
    .type linkpy_transition, @function
linkpy_transition:
    .cfi_startproc
    pushq %rdx                      /* P at CFA-16 */
.Lpushed:
    .cfi_adjust_cfa_offset 8
    movq %rdi, %rax
    movq %rsi, %rdi
    call *%rax
.Lreturned:
    addq $8, %rsp
.Lpopped:
    .cfi_adjust_cfa_offset -8
    ret
    .cfi_endproc
.Lend:
    .size linkpy_transition, .-linkpy_transition

    .section .debug_frame,"",@progbits
.Lcie:
    .long .Lcie_end - .Lcie_start
.Lcie_start:
    .long 0xffffffff                /* CIE id */
    .byte 3                         /* version */
    .asciz ""                       /* augmentation */
    .uleb128 1                      /* code alignment */
    .sleb128 -8                     /* data alignment */
    .uleb128 16                     /* return address register */
    .byte 0x0c; .uleb128 7; .uleb128 8      /* DW_CFA_def_cfa rsp, 8 */
    .byte 0x90; .uleb128 1                  /* DW_CFA_offset ra, cfa-8 */
    .balign 8
.Lcie_end:
    .long .Lfde_end - .Lfde_start
.Lfde_start:
    .long .Lcie
    .quad linkpy_transition
    .quad .Lend - linkpy_transition
    .byte 0x02, .Lpushed - linkpy_transition    /* DW_CFA_advance_loc1 */
    .byte 0x0e; .uleb128 16                     /* DW_CFA_def_cfa_offset 16 */
    .byte 0x0a                                  /* DW_CFA_remember_state */
    PY_SHIM_RAW                                 /* the transition, up to the return address */
    .byte 0x02, .Lreturned - .Lpushed           /* DW_CFA_advance_loc1 */
    .byte 0x0b                                  /* DW_CFA_restore_state: native again */
    .byte 0x02, .Lpopped - .Lreturned
    .byte 0x0e; .uleb128 8                      /* DW_CFA_def_cfa_offset 8 */
    .balign 8
.Lfde_end:
    .section .note.GNU-stack,"",@progbits
