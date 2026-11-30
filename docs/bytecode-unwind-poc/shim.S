/* The "transition" shim: void shim_call(void (*fn)(void), struct pyframe *P)
 *
 * It really returns to its native caller, but from the call onwards its
 * frame information describes the *Python* caller instead: the return
 * address is P's current bytecode address. */
#include "cfi_gen.inc"

    .text
    .globl shim_call
    .type shim_call, @function
shim_call:
    .cfi_startproc
    pushq %rsi                      /* P now lives at CFA-16 */
    .cfi_adjust_cfa_offset 8
    .cfi_remember_state
    PY_SHIM_CFI
    call *%rdi
    .cfi_restore_state
    addq $8, %rsp
    .cfi_adjust_cfa_offset -8
    ret
    .cfi_endproc
    .size shim_call, .-shim_call
/* The same transition with nothing stashed: void shim_call_tls(void (*fn)(void))
 * The frame information finds the current Python frame through the thread
 * state, so it could be attached to a call site in code we did not write. */
    .globl shim_call_tls
    .type shim_call_tls, @function
shim_call_tls:
    .cfi_startproc
    subq $8, %rsp
    .cfi_adjust_cfa_offset 8
    .cfi_remember_state
    PY_SHIM_TLS_CFI
    call *%rdi
    .cfi_restore_state
    addq $8, %rsp
    .cfi_adjust_cfa_offset -8
    ret
    .cfi_endproc
    .size shim_call_tls, .-shim_call_tls
    .section .note.GNU-stack,"",@progbits
