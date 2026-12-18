#!/bin/sh
# Usage: check.sh <main>. Each call fails: the Lua error object (with its
# traceback) or what the conversion refused is printed, then LinkPy's line
# naming the function, and the process dies with a nonzero status before
# main gets a result. The Lua mirror of ../raise/check.sh.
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
run boom "the call failed" 'mymod\.lua:[0-9]+: boom 1$'
grep -q '^stack traceback:$' "$err" || { echo "no traceback"; exit 1; }
run notint "cannot convert the return value" '^linkpy: expected an integer or a number for a C integer, got string$'
run toobig "cannot convert the return value" '^linkpy: 1\.18059e\+21 does not fit a C integer$'
run negative "cannot convert the return value" '^linkpy: -1 does not fit an unsigned C integer$'
echo "calls failed"
