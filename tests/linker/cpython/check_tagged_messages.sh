#!/bin/sh
# $1 = a linkpy test binary, run from its work directory; the rest are basic
# regexes, each of which a line of its stderr matches.
set -e
main=$1
shift
err=$(mktemp)
trap 'rm -f "$err"' EXIT
status=0
"$main" 2> "$err" || status=$?
cat "$err"
[ "$status" -eq 0 ]
for want; do
    grep -q "$want" "$err" || { printf 'not on stderr: %s\n' "$want"; exit 1; }
done
