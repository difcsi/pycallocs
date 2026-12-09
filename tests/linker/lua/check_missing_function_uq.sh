#!/bin/sh
# Usage: check_missing_function_uq.sh <refused|first_call> <main>. $2 is a
# uniqtype main whose stubs include mytest.divide (simple_divide_uniqtype,
# dlopen_divide_uniqtype), run from its work directory. Run it beside a copy
# of its modules whose mytest.lua has no divide(), on a fresh check cache:
# the link-time check reports mytest.divide. A start-up library refuses the
# load (exit 1, before main gets a result); a dlopen()ed one's refusal is the
# loader's (linkpy_uq_bind_pending), so a call into it aborts with the same
# report.
# The Lua mirror of ../uniqtype/check_missing_function_uq.sh.
set -e
mode=$1
main=$2
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src"
cp src/*.lua "$work/src/"
printf 'local M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' > "$work/src/mytest.lua"
# A dlopen() main loads ./libinit.so.
ln -s "$PWD/libinit.so" "$work/libinit.so"
export LINKPY_CACHE_DIR=$cache
if [ "$mode" = refused ]; then
    refusing="refusing to bind"
else
    refusing="refusing to call into"
fi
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
grep -q "^linkpy: ERROR: $refusing libinit\.so: 1 of 1 Lua function(s) missing$" "$work/err"
echo "load refused"

# A module that does not load at all is refused too, with Lua's reason.
rm "$work/src/mytest.lua"
run
grep -q "^linkpy: ERROR: mytest\.divide: cannot load module mytest: module 'mytest' not found" "$work/err"
grep -q "^linkpy: ERROR: $refusing libinit\.so: 1 of 1 Lua function(s) missing$" "$work/err"
echo "load refused"
