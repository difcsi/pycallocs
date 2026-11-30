#!/bin/sh
# Python frames below ANY native code, not only what a transition reached:
# post-process the patched CPython with evalframes.py and show a backtrace
# with the patched gdb (stock gdb cannot read fs_base in frame rules).
# Usage: ./pyframes.sh [CASE [ARGS...]]
#   CASE: builtin (default) | ext | ctypes | sleep | nested | thread | deep N
#         (see anywhere.py)
# Environment: CPYTHON_BUILD (default ./build-cpython); GDB, default the one
# gdb-build.sh builds in contrib/gdb.
set -e
cd "$(dirname "$0")"
build=${CPYTHON_BUILD:-$PWD/build-cpython}
[ -x "$build/python" ] || { echo "no $build/python: run ./cpython-build.sh first" >&2; exit 1; }
gdbdir=$(git rev-parse --show-toplevel)/contrib/gdb/build-pycallocs/gdb
if [ -z "$GDB" ]; then
    [ -x "$gdbdir/gdb" ] || { echo "no $gdbdir/gdb: run ./gdb-build.sh first" >&2; exit 1; }
    GDB="$gdbdir/gdb --data-directory=$gdbdir/data-directory"
fi
if [ ! "$build/python-pyframes" -nt "$build/python" ]; then
    python3 evalframes.py "$build/python" "$build/python-pyframes"
fi
case=${1:-builtin}
[ $# -gt 0 ] && shift
case $case in
    sleep)  at=clock_nanosleep ;;
    ext)    at=crc32 ;;
    ctypes) at=usleep ;;
    *)      at=os_getpid ;;
esac
exec $GDB -q -batch \
    -ex "set breakpoint pending on" -ex "set filename-display basename" \
    -ex "set print frame-arguments none" -ex "break $at" -ex run -ex bt \
    --args "$build/python-pyframes" anywhere.py "$case" "$@"
