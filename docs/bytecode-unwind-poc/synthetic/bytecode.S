/* Fake "bytecode": three functions' worth of 16-bit code units living in
 * their own section, covered by ONE hand-written FDE.
 *
 * Build variants:
 *   -DPYBC_FLAGS='"aw"'  data section (default)   -DPYBC_FLAGS='"ax"' text-like
 *   -DPYBC_SYMTYPE=@object (default)              -DPYBC_SYMTYPE=@function
 */
#include "cfi_gen.inc"
#ifndef PYBC_FLAGS
#define PYBC_FLAGS "aw"
#endif
#ifndef PYBC_SYMTYPE
#define PYBC_SYMTYPE @object
#endif

    .section pybc, PYBC_FLAGS, @progbits
    .balign 16
    .globl pybc_start
pybc_start:
    .cfi_startproc
    PY_BYTECODE_CFI

    .macro FAKECODE name
    .balign 16
    .globl \name
    .type \name, PYBC_SYMTYPE
\name:
    .fill 32, 2, 0x0009            /* 32 code units */
    .size \name, .-\name
    .endm

    FAKECODE pymod_code
    FAKECODE pybar_code
    FAKECODE pyfoo_code

    .cfi_endproc
    .globl pybc_end
pybc_end:
    .section .note.GNU-stack,"",@progbits
