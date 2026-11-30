/* Two views of one frame:
 *   .eh_frame    (run-time unwinders: exceptions, backtrace()) -- the truth
 *   .debug_frame (debuggers)                                   -- the Python view */
#include "cfi_gen.inc"   /* PY_SHIM_RAW */
    .text
    .globl shim_call
    .type shim_call, @function
shim_call:
    .cfi_startproc
    pushq %rsi                      /* P at CFA-16 */
    .cfi_adjust_cfa_offset 8
    call *%rdi
    addq $8, %rsp
    .cfi_adjust_cfa_offset -8
    ret
    .cfi_endproc
.Lshim_end:
    .size shim_call, .-shim_call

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
    .quad shim_call
    .quad .Lshim_end - shim_call
    .byte 0x41                              /* DW_CFA_advance_loc 1: past the push */
    .byte 0x0e; .uleb128 16                 /* DW_CFA_def_cfa_offset 16 */
    PY_SHIM_RAW
    .balign 8
.Lfde_end:
    .section .note.GNU-stack,"",@progbits
