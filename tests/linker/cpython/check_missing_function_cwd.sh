#!/bin/sh
# $1 = the simple_divide test binary, run from its work directory. Its modules
# are copied into an empty working directory, with no src: the linkstub's
# interpreter does not search the working directory, so the check does not
# either, and the load is refused rather than failing at the first call.
set -e
main=$1
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
cp src/*.py "$work/"
export LINKPY_CACHE_DIR=$cache
status=0
(cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
cat "$work/err"
echo "exit status: $status"
[ "$status" -eq 1 ]
grep -q "^linkpy: ERROR: mytest\.divide .*: cannot import module mytest: ModuleNotFoundError" "$work/err"
if grep -q 'Result' "$work/out"; then echo "main ran"; exit 1; fi
