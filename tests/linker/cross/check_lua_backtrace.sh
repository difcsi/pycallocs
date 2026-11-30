#!/bin/sh
# check_lua_backtrace.sh GDB LUA APP.lua
#
# A Lua host calls a native function through its linkpy binding. Stopped in
# that function (the linkstub's extern "C" `divide`), the debugger's backtrace
# must show the Lua functions that made the call, by name and line -- not the
# interpreter's C frames -- and then carry on into the native frames that
# entered Lua.
#
# Needs a Lua that exports lua_callnative (the CMake side only registers the
# test then). Run with the environment of a cross test; the auditor is handed
# to the inferior only, so gdb itself is not audited.
set -u
gdb=$1 lua=$2 app=$3
audit=${LD_AUDIT:?LD_AUDIT must name the auditor}
unset LD_AUDIT

out=$("$gdb" -q -batch \
        -ex "set startup-with-shell off" \
        -ex "set environment LD_AUDIT=$audit" \
        -ex "set breakpoint pending on" \
        -ex "set print frame-arguments none" \
        -ex "break divide" -ex run -ex bt \
        --args "$lua" "$app" 2>&1)
printf '%s\n' "$out" | grep -E '^#|^Breakpoint|rror|stopped'

frames=$(printf '%s\n' "$out" | grep -E '^#[0-9]+')
fail() { echo "FAIL: $1"; exit 1; }

printf '%s\n' "$frames" | grep -q '^#0 .*divide' \
    || fail "did not stop in the callee (divide)"

# The three frames after the transition are Lua's, by name and line:
# inner() called divide, outer() called inner(), the chunk called outer().
after=$(printf '%s\n' "$frames" | sed -n '/luaW_transitionshim/,$p' | sed -n '2,4p')
[ -n "$after" ] || fail "no transition frame in the backtrace"
expect() {
    printf '%s\n' "$after" | sed -n "$1p" | grep -q -E " in $2 \(\) at .*app\.lua:$3\$" \
        || fail "frame $1 after the transition is not $2 () at app.lua:$3"
}
expect 1 inner 9
expect 2 outer 14
expect 3 'main chunk' 18

# The binding and the interpreter loop that ran it are no longer in the trace...
printf '%s\n' "$frames" | grep -q -E 'linkpy_wrap_|luaV_execute' \
    && fail "the interpreter's own frames are still in the backtrace"
# ...and the trace continues into the native frames below Lua.
printf '%s\n' "$frames" | sed -n '/luaW_transitionshim/,$p' | grep -q -E ' main \(' \
    || fail "the backtrace does not continue into the native frames that entered Lua"

echo "ok: Lua frames between the callee and main"
