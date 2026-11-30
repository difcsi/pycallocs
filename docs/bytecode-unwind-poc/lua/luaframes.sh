#!/bin/sh
# Lua frames below ANY native code, not only what lua_callnative reached:
# post-process the patched Lua with ../evalframes.py and show a backtrace with
# the patched gdb (stock gdb cannot read fs_base in frame rules).
# Usage: ./luaframes.sh [CASE [ARGS...]]
#   CASE: builtin (default) | pcall | sort | coroutine | deep N
#         (see anywhere.lua)
# Environment: LUA_BUILD (default ./build-lua); GDB, default the one
# ../gdb-build.sh builds in contrib/gdb.
set -e
cd "$(dirname "$0")"
build=${LUA_BUILD:-$PWD/build-lua}
[ -x "$build/lua" ] || { echo "no $build/lua: run ./lua-build.sh first" >&2; exit 1; }
gdbdir=$(git rev-parse --show-toplevel)/contrib/gdb/build-pycallocs/gdb
if [ -z "$GDB" ]; then
    [ -x "$gdbdir/gdb" ] || { echo "no $gdbdir/gdb: run ../gdb-build.sh first" >&2; exit 1; }
    GDB="$gdbdir/gdb --data-directory=$gdbdir/data-directory"
fi
if [ ! "$build/lua-luaframes" -nt "$build/lua" ]; then
    python3 ../evalframes.py "$build/lua" "$build/lua-luaframes"
fi
exec $GDB -q -batch \
    -ex "set breakpoint pending on" -ex "set filename-display basename" \
    -ex "set print frame-arguments none" -ex "break os_time" -ex run -ex bt \
    --args "$build/lua-luaframes" anywhere.lua "$@"
