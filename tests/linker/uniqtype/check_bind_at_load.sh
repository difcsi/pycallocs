#!/bin/sh
# Usage: check_bind_at_load.sh <main>, bind_pending's main, run from its work
# directory: a dlopen()ed stub library with a function LinkPy cannot marshal.
# The dlopen returns (no exit in the constructor), bind_pending reports the
# refusal, the library was bound as it loaded (no fallback warning), and a
# call into it then aborts with the same error, before main gets a result.
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
status=0
"$1" call > "$out" 2> "$err" || status=$?
cat "$out"
grep '^linkpy' "$err"
echo "exit status: $status"
[ "$status" -ne 0 ] && [ "$status" -ne 1 ] || exit 1
grep -q '^bind_pending: 1: linkpy: ERROR: badunion\.takes_union: parameter 1: union Number' "$out" || exit 1
grep -q '^ok$' "$out" || { echo "the dlopen or bind_pending failed"; exit 1; }
if grep -q '^linkpy: WARNING: liballocs has no type' "$err"; then echo "deferred, not bound at load"; exit 1; fi
grep -q '^linkpy: ERROR: badunion\.takes_union: parameter 1: union Number' "$err" || exit 1
if grep -q 'Result' "$out"; then echo "main got a result"; exit 1; fi
echo "bound at load"
