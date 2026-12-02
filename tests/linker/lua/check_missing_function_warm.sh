#!/bin/sh
# $1 = the simple_divide test binary, run from its work directory. A first
# run beside a copy of its modules stores the linkstub; then divide() is
# deleted from mytest.lua. The next start finds the linkstub in the cache (its
# key does not cover the Lua sources) and still refuses the load.
set -e
main=$1
here=$(cd "$(dirname "$0")" && pwd)
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src"
cp src/*.lua "$work/src/"
export LINKPY_CACHE_DIR=$cache
export LINKPY_TEST_COMPILE_LOG=$cache/compiles.log
export LINKSTUB_BUILD_CMD="sh $here/../cpython/logged_build.sh $LINKSTUB_BUILD_CMD"
(cd "$work" && "$main") > "$work/out"
grep -q 'Result' "$work/out"
[ -n "$(find "$cache" -name liblinkstub.so)" ]
printf 'local M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' > "$work/src/mytest.lua"
status=0
(cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
cat "$work/err"
echo "exit status: $status"
[ "$status" -eq 1 ]
grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$work/err"
if grep -q 'Result' "$work/out"; then echo "main ran"; exit 1; fi
n=$(wc -l < "$cache/compiles.log")
echo "compiler invocations: $n"
[ "$n" -eq 1 ]
