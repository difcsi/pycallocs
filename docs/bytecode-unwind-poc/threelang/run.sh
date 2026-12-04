#!/bin/sh
# One backtrace with C, Lua and Python frames in it, from stock gdb:
#
#   Python (app.py)  calls a Lua function through its linkpy binding;
#   Lua (src/mytest.lua)  calls a C function through lua_callnative;
#   C (c_function, in ../lua/unwtest.c)  is where the debugger stops.
#
# Usage: ./run.sh [GDB-COMMAND...]     (default: bt)
# Environment: THREELANG_BUILD (default ./build, from ./setup.sh); GDB.
set -e
cd "$(dirname "$0")"
here=$PWD
build=${THREELANG_BUILD:-$here/build}
[ -d "$build/linker" ] || { echo "no $build/linker: run ./setup.sh first" >&2; exit 1; }
work=$build/work
mkdir -p "$work"
ln -sfn "$here/src" "$work/src"
ln -sf "$build/linker/tests/cross/py_calls_lua_divide/libinit.so" "$work/libinit.so"
${CC:-gcc} -g -O2 -fPIC -shared -I"$build/lua" -o "$work/unwtest.so" ../lua/unwtest.c

# The environment linkpy's own Python-host/Lua-callee test runs in.
env_file=$work/env.sh
(cd "$build/linker" && ctest --show-only=json-v1) | python3 -c '
import json, shlex, sys
test = next(t for t in json.load(sys.stdin)["tests"] if t["name"] == "cross_py_calls_lua_divide")
props = {p["name"]: p["value"] for p in test["properties"]}
for kv in props["ENVIRONMENT"]:
    k, v = kv.split("=", 1)
    print("export %s=%s" % (k, shlex.quote(v)))
print("python=%s" % shlex.quote(test["command"][0]))
' > "$env_file"
. "$env_file"
audit=$LD_AUDIT
unset LD_AUDIT                  # for the inferior only: gdb itself is not audited
export LUA_CPATH="$work/?.so"

[ $# -gt 0 ] || set -- bt
cmds=
for c in "$@"; do cmds="$cmds -ex \"$c\""; done
cd "$work"
eval exec ${GDB:-gdb} -q -batch \
    -ex '"set startup-with-shell off"' -ex '"set environment LD_AUDIT='"$audit"'"' \
    -ex '"set breakpoint pending on"' -ex '"set filename-display basename"' \
    -ex '"set print frame-arguments none"' -ex '"break c_function"' -ex run \
    $cmds --args '"$python"' '"$here/app.py"'
