#!/bin/sh
# C calls into Python: a C program (host.c) calls the Python function
# plugin.handle(), which calls back into C.  Stopped in that C function,
# stock gdb shows C, Python and C frames, down to the program's own main().
# Usage: ./run.sh [GDB-COMMAND...]     (default: bt)
# Environment: VARIANT=direct makes the call back without the transition (the
#   backtrace of today); CPYTHON_BUILD (default ../build-cpython), CC, GDB.
set -e
cd "$(dirname "$0")"
build=${CPYTHON_BUILD:-$PWD/../build-cpython}
[ -f "$build/libpython3.15.a" ] || { echo "no $build/libpython3.15.a: run ../cpython-build.sh first" >&2; exit 1; }
${CC:-gcc} -g -O2 -I"$build" -I"$build/Include" -o host host.c \
    "$build/libpython3.15.a" -lm -ldl -Wl,--export-dynamic -Wl,--no-warn-rwx-segments
# An in-tree CPython build has no installed layout: say where its library is.
# For the program only: gdb has a Python of its own.
home=$build
path=$PWD:$build/Lib:$build/$(cat "$build/pybuilddir.txt")
[ $# -gt 0 ] || set -- bt
cmds=
for c in "$@"; do cmds="$cmds -ex \"$c\""; done
eval exec ${GDB:-gdb} -q -batch \
    -ex '"set environment PYTHONHOME='"$home"'"' -ex '"set environment PYTHONPATH='"$path"'"' \
    -ex '"set breakpoint pending on"' -ex '"set filename-display basename"' \
    -ex '"set print frame-arguments none"' -ex '"break report_impl"' -ex run \
    $cmds --args ./host $VARIANT
