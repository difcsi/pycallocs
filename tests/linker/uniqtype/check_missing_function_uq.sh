#!/bin/sh
# Usage: check_missing_function_uq.sh <refused|first_call> <main>. $2 is a
# uniqtype main whose stubs include mytest.divide (simple_divide_uniqtype,
# dlopen_divide_uniqtype), run from its work directory. Run it beside a copy
# of its modules whose mytest.py has no divide(), on a fresh check cache:
# the link-time check reports mytest.divide. A start-up library refuses the
# load (exit 1, before main gets a result); a dlopen()ed one's refusal is the
# loader's (linkpy_uq_bind_pending), so a call into it aborts with the same
# report.
set -e
mode=$1
main=$2
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src"
cp src/*.py "$work/src/"
printf 'def phelloworld():\n    return 1\n' > "$work/src/mytest.py"
# A dlopen() main loads ./libinit.so.
ln -s "$PWD/libinit.so" "$work/libinit.so"
export LINKPY_CACHE_DIR=$cache
status=0
(cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
grep '^linkpy' "$work/err" || true
echo "exit status: $status"
if [ "$mode" = refused ]; then
    [ "$status" -eq 1 ]
    refusing="refusing to bind"
else
    [ "$status" -ne 0 ] && [ "$status" -ne 1 ]
    refusing="refusing to call into"
fi
grep -q '^linkpy: ERROR: mytest\.divide: module mytest has no function divide$' "$work/err"
grep -q "^linkpy: ERROR: $refusing libinit\.so: 1 of " "$work/err"
if grep -q 'Result' "$work/out"; then echo "main got a result"; exit 1; fi
echo "load refused"

# An interpreter the check cannot run refuses the load too.
[ "$mode" = refused ] || exit 0
status=0
(cd "$work" && LINKPY_PYTHON=/nonexistent/python "$main") > "$work/out" 2> "$work/err" || status=$?
grep '^linkpy' "$work/err" || true
[ "$status" -eq 1 ]
grep -q '^linkpy: ERROR: refusing to bind libinit\.so: the check .* did not finish' "$work/err"
