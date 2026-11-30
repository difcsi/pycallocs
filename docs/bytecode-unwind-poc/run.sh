#!/bin/sh
# Build the test extension and show the mixed Python/native backtrace in gdb.
# Usage: ./run.sh [VARIANT [SCRIPT [SCRIPT_ARGS...]]]
#   VARIANT: call_native_cpython (default) | call_native_split | call_native
#            | call_native_tlsvar | call_native_tls | call_native_inline
#            (see pyshim.c)
#   SCRIPT:  demo.py (default) | deep.py | loop.py
# Environment: CPYTHON_BUILD (default ./build-cpython), CC, GDB_EXTRA,
#   GDB (default gdb; e.g. the patched one, "contrib/gdb/build-pycallocs/gdb/gdb
#   --data-directory=contrib/gdb/build-pycallocs/gdb/data-directory").
set -e
cd "$(dirname "$0")"
build=${CPYTHON_BUILD:-$PWD/build-cpython}
[ -x "$build/python" ] || { echo "no $build/python: run ./cpython-build.sh first" >&2; exit 1; }
. ./constants.sh
python3 gencfi.py $FRAME $SPACE $TLS > cfi_gen.inc
python3 gencfi.py $FRAME $SPACE $TLS $TLSVAR fmt=c > cfi_gen.h
${CC:-gcc} -g -O2 -fPIC -shared -Wl,-Bsymbolic -I"$build" -I"$build/Include" \
    -o pyshim.so pyshim.c shim.S transition.S
variant=${1:-call_native_cpython}
script=${2:-demo.py}
[ $# -gt 2 ] && shift 2 || shift $#
PYTHONPATH=. exec ${GDB:-gdb} -q -batch \
    -ex "set breakpoint pending on" -ex "set filename-display basename" \
    -ex "set print frame-arguments none" -ex "break c_function" -ex run \
    ${GDB_EXTRA:+-ex "$GDB_EXTRA"} -ex bt \
    --args "$build/python" "$script" "$variant" "$@"
