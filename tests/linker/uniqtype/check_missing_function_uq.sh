#!/bin/sh
# Usage: check_missing_function_uq.sh <py|lua> <refused|first_call|lazy> <main>.
# $3 is a uniqtype main whose stubs include mytest.divide
# (simple_divide_uniqtype, dlopen_divide_uniqtype), run from its work
# directory. Run it beside a copy of its modules whose mytest has no
# divide(), on a fresh check cache: the link-time check reports
# mytest.divide. A start-up library refuses the load (exit 1, before main
# gets a result); a dlopen()ed one's refusal is the loader's
# (linkpy_uq_bind_pending), so a call into it aborts with the same report.
# lazy (run with LINKPY_UQ_FORCE_LAZY=1): the dlopen()ed one binds at its
# first call, which refuses the call into it.
set -e
lang=$1
mode=$2
main=$3
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src"
cp src/*."$lang" "$work/src/"
if [ "$lang" = py ]; then
    printf 'def phelloworld():\n    return 1\n' > "$work/src/mytest.py"
    missing="1 of "
else
    printf 'local M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' > "$work/src/mytest.lua"
    missing="1 of 1 Lua function(s) missing\$"
fi
# A dlopen() main loads ./libinit.so.
ln -s "$PWD/libinit.so" "$work/libinit.so"
export LINKPY_CACHE_DIR=$cache
refusing="refusing to load"
[ "$mode" != lazy ] || refusing="refusing to call into"
run() {
    status=0
    (cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
    grep '^linkpy' "$work/err" || true
    echo "exit status: $status"
    if [ "$mode" = refused ]; then
        [ "$status" -eq 1 ]
    else
        [ "$status" -ne 0 ] && [ "$status" -ne 1 ]
    fi
    if grep -q 'Result' "$work/out"; then echo "main got a result"; exit 1; fi
}
run
grep -q '^linkpy: ERROR: mytest\.divide: module mytest has no function divide$' "$work/err"
grep -q "^linkpy: ERROR: $refusing libinit\.so: $missing" "$work/err"
echo "load refused"

if [ "$lang" = lua ]; then
    # A module that does not load at all is refused too, with Lua's reason.
    rm "$work/src/mytest.lua"
    run
    grep -q "^linkpy: ERROR: mytest\.divide: cannot load module mytest: module 'mytest' not found" "$work/err"
    grep -q "^linkpy: ERROR: $refusing libinit\.so: $missing" "$work/err"
    echo "load refused"
elif [ "$mode" = refused ]; then
    # An interpreter the check cannot run refuses the load too.
    status=0
    (cd "$work" && LINKPY_PYTHON=/nonexistent/python "$main") > "$work/out" 2> "$work/err" || status=$?
    grep '^linkpy' "$work/err" || true
    [ "$status" -eq 1 ]
    grep -q '^linkpy: ERROR: refusing to load libinit\.so: the check .* did not finish' "$work/err"
fi
