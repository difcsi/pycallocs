#!/bin/sh
# $1 = the simple_divide test binary, run from its work directory; $2 = objcopy.
# An auditor without a build-id still works, but says on every start that it
# hashes its whole file for the linkstub cache key; the one built here, with a
# build-id, says nothing.
set -e
main=$1
objcopy=$2
cache=$(mktemp -d)
trap 'rm -rf "$cache"' EXIT
export LINKPY_CACHE_DIR=$cache
"$main" > "$cache/out" 2> "$cache/err"
cat "$cache/err"
[ ! -s "$cache/err" ]
"$objcopy" --remove-section=.note.gnu.build-id "$LD_AUDIT" "$cache/audit.so"
for run in 1 2; do
    LD_AUDIT=$cache/audit.so "$main" > "$cache/out" 2> "$cache/err"
    cat "$cache/err"
    grep -q 'Result' "$cache/out"
    grep -q "^linkpy: WARNING: $cache/audit.so has no build-id" "$cache/err"
done
