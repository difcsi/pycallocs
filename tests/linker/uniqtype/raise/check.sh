#!/bin/sh
# Usage: check.sh <main>. The call into Python raises: the process dies
# with a nonzero status, after the traceback and LinkPy's line naming the
# function, and main gets no result.
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
status=0
"$1" > "$out" 2> "$err" || status=$?
cat "$err"
echo "exit status: $status"
[ "$status" -ne 0 ] || exit 1
grep -q '^Traceback (most recent call last):$' "$err" || { echo "no traceback"; exit 1; }
grep -q '^ValueError: boom 1$' "$err" || { echo "no ValueError"; exit 1; }
grep -q '^linkpy: ERROR: mymod\.boom: the call failed$' "$err" || { echo "no linkpy line"; exit 1; }
if grep -q 'Result' "$out"; then echo "main got a result"; exit 1; fi
echo "call failed"
