#!/bin/sh
# Build the test module and show a mixed Lua/native backtrace in gdb.
# Usage: ./run.sh [SCRIPT [ARGS...]]
#   demo.lua (default)       recursion, a method, a call through pcall
#   more.lua coroutine|anon|dump|reuse|deep N
# Environment: LUA_BUILD (default ./build-lua), CC, GDB (as ../run.sh).
set -e
cd "$(dirname "$0")"
build=${LUA_BUILD:-$PWD/build-lua}
[ -x "$build/lua" ] || { echo "no $build/lua: run ./lua-build.sh first" >&2; exit 1; }
${CC:-gcc} -g -O2 -fPIC -shared -I"$build" -o unwtest.so unwtest.c
script=${1:-demo.lua}
[ $# -gt 0 ] && shift
LUA_CPATH="./?.so" exec ${GDB:-gdb} -q -batch \
    -ex "set breakpoint pending on" -ex "set filename-display basename" \
    -ex "set print frame-arguments none" -ex "break c_function" -ex run -ex bt \
    --args "$build/lua" "$script" "$@"
