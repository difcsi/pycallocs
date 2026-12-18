#!/bin/sh
# Usage: check.sh <main>. Each call fails: the traceback of what Python
# raised, or of what the conversion refused, is printed, then LinkPy's line
# naming the function, and the process dies with a nonzero status before
# main gets a result. ../raise_lua/check.sh is its Lua mirror.
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
# run <call> <what LinkPy says> <a line of what was printed before it>
run() {
    status=0
    "$main" "$1" > "$out" 2> "$err" || status=$?
    cat "$err"
    echo "$1: exit status: $status"
    [ "$status" -ne 0 ] || exit 1
    grep -q "^linkpy: ERROR: mymod\.$1: $2\$" "$err" || { echo "no linkpy line"; exit 1; }
    grep -Eq "$3" "$err" || { echo "nothing matches: $3"; exit 1; }
    if grep -q 'Result' "$out"; then echo "main got a result"; exit 1; fi
}
main=$1
run boom "the call failed" '^ValueError: boom 1$'
grep -q '^Traceback (most recent call last):$' "$err" || { echo "no traceback"; exit 1; }
run notint "cannot convert the return value" '^TypeError: linkpy: expected an int or a float for a C integer, got str$'
# Past the 64-bit range: an error, where the JIT path truncates.
run toobig "cannot convert the return value" '^OverflowError: int too big to convert$'
run negative "cannot convert the return value" "^OverflowError: can't convert negative int to unsigned\$"
# A float outside the 64-bit range, as in Lua.
run toobigf "cannot convert the return value" '^OverflowError: linkpy: 1e\+300 does not fit a C integer$'
echo "calls failed"
