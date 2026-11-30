# Constants for gencfi.py, used by the stand-alone shims of pyshim.c only.
# (The patched CPython needs none: its rules take structure offsets from the
# compiler.)  Sourced by run.sh.  Valid for CPython 3.15.0a2+ on x86-64 with
# the GIL; offsets.c prints them for another build.

# _PyInterpreterFrame layout.
FRAME="previous=8 instr_ptr=56 owner=74 interp=3"

# Python PC space = bytecode address + SHADOW (_PyCode_ARENA_SIZE in CPython's
# pycore_unwind.h).
SPACE="shadow=0x10000000"

# _Py_tss_tstate relative to fs_base, and offsetof(PyThreadState, current_frame).
# Only the fs_base variants use this.
TLS="tls=-8:72"

# Offset of pyshim_frame in pyshim.so's TLS block (its only TLS variable).
TLSVAR="tlsvar=0"
