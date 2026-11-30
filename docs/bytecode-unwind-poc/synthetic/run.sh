#!/bin/sh
# The mechanism with no CPython: fake interpreter frames and fake bytecode.
# Builds two programs and prints, for each, what gdb and glibc backtrace() see.
#   synth        transition rules in .eh_frame   (both see the Python view)
#   synth_split  truthful .eh_frame + Python-view .debug_frame
#                (gdb sees Python frames, backtrace() the native stack)
# Usage: ./run.sh [DEPTH]     recursion depth of the fake pyfoo (default 2)
set -e
cd "$(dirname "$0")"
python3 ../gencfi.py previous=8 instr_ptr=56 owner=74 interp=3 step=16 > cfi_gen.inc
${CC:-gcc} -g -O0 -o synth main.c shim.S bytecode.S
${CC:-gcc} -g -O0 -o synth_split main.c shim_split.S bytecode.S
for prog in synth synth_split; do
    echo "=== $prog: in-process"
    ./$prog "${1:-2}"
    echo "=== $prog: gdb"
    gdb -q -batch -ex "break c_function" -ex "run ${1:-2}" -ex bt ./$prog 2>&1 | grep -E '^#|stopped'
done
