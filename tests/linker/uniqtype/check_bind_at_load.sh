#!/bin/sh
# Usage: check_bind_at_load.sh <at_load|lazy> <main>, bind_pending's main,
# run from its work directory: a dlopen()ed stub library with a function
# LinkPy cannot marshal. The dlopen returns (no exit in the constructor),
# bind_pending reports the refusal, and a call into it then aborts with the
# same error, before main gets a result. at_load: the library was bound as it
# loaded (no fallback warning). lazy (run with LINKPY_UQ_FORCE_LAZY=1): it
# took the lazy fallback, which warns once.
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
mode=$1
status=0
"$2" call > "$out" 2> "$err" || status=$?
cat "$out"
grep '^linkpy' "$err"
echo "exit status: $status"
[ "$status" -ne 0 ] && [ "$status" -ne 1 ] || exit 1
grep -q '^bind_pending: 1: linkpy: ERROR: badunion\.takes_union: parameter 1: union Number' "$out" || exit 1
grep -q '^ok$' "$out" || { echo "the dlopen or bind_pending failed"; exit 1; }
warnings=$(grep -c '^linkpy: WARNING: libinit\.so: binding at the first call, not at load: ' "$err")
if [ "$mode" = at_load ] && [ "$warnings" -ne 0 ]; then echo "deferred, not bound at load"; exit 1; fi
if [ "$mode" = lazy ] && [ "$warnings" -ne 1 ]; then echo "$warnings fallback warnings, not 1"; exit 1; fi
if [ "$mode" = lazy ] && ! grep -q 'not at load: LINKPY_UQ_FORCE_LAZY=1 forces the lazy fallback' "$err"; then
    echo "the warning does not name LINKPY_UQ_FORCE_LAZY"; exit 1
fi
grep -q '^linkpy: ERROR: badunion\.takes_union: parameter 1: union Number' "$err" || exit 1
if grep -q 'Result' "$out"; then echo "main got a result"; exit 1; fi
[ "$mode" = at_load ] && echo "bound at load" || echo "bound lazily"
