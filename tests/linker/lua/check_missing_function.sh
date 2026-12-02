#!/bin/sh
# $1 = a linkpy test binary whose stubs include mytest.divide (simple_divide,
# dlopen_divide), run from its work directory. Run it beside a copy of its
# modules whose mytest.lua has no divide(), on a fresh cache: the load is
# refused with a diagnostic naming mytest.divide, before main gets a result
# and before anything is compiled or cached.
set -e
main=$1
here=$(cd "$(dirname "$0")" && pwd)
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src"
cp src/*.lua "$work/src/"
printf 'local M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' > "$work/src/mytest.lua"
export LINKPY_CACHE_DIR=$cache
export LINKPY_TEST_COMPILE_LOG=$cache/compiles.log
export LINKSTUB_BUILD_CMD="sh $here/../cpython/logged_build.sh $LINKSTUB_BUILD_CMD"
status=0
(cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
cat "$work/err"
echo "exit status: $status"
[ "$status" -eq 1 ]
grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$work/err"
grep -q '^linkpy: ERROR: refusing to load libinit\.so: 1 of 1 Lua function(s) missing$' "$work/err"
if grep -q 'Result' "$work/out"; then echo "main ran"; exit 1; fi
if [ -e "$cache/compiles.log" ]; then echo "the linkstub was compiled"; exit 1; fi
if [ -n "$(find "$cache" -name liblinkstub.so)" ]; then echo "a linkstub was cached"; exit 1; fi
echo "load refused, nothing compiled"

# A module that does not load at all is refused too, with Lua's reason.
rm "$work/src/mytest.lua"
status=0
(cd "$work" && "$main") > "$work/out" 2> "$work/err" || status=$?
cat "$work/err"
[ "$status" -eq 1 ]
grep -q "^linkpy: ERROR: mytest\.divide .*: cannot load module mytest: module 'mytest' not found" "$work/err"
