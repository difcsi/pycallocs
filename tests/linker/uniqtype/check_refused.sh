#!/bin/sh
# Usage: check_refused.sh <regex> <program> [args...]. The program's load is
# refused: it exits with status 1, before main prints anything, and its
# stderr has a line matching <regex> (grep -E).
regex=$1
shift
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
status=0
"$@" > "$out" 2> "$err" || status=$?
grep '^linkpy' "$err"
echo "exit status: $status"
[ "$status" -eq 1 ] || exit 1
grep -Eq "$regex" "$err" || { echo "no line matches: $regex"; exit 1; }
[ ! -s "$out" ] || { echo "main ran:"; cat "$out"; exit 1; }
echo "load refused"
