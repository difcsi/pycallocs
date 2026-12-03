#!/bin/sh
# $1 = the simple_divide test binary, run from its work directory, with its
# module in a LUA_PATH directory and nothing in src. The module logs each
# load: the linkstub loads it on every run, the check only when its record
# does not hold. An unchanged program is checked once (LINKPY_CHECK_CACHE=0
# checks again); a module that shadows it from an earlier template (./?.lua)
# is caught, a failed check is not stored, and a divide() deleted after a pass
# is caught.
set -e
main=$1
cache=$(mktemp -d)
work=$(mktemp -d)
logs=$(mktemp -d)
trap 'rm -rf "$cache" "$work" "$logs"' EXIT
mkdir "$work/lib"
log=$logs/loads
: > "$log"
logging='local f = io.open(os.getenv("LINKPY_TEST_LOAD_LOG"), "a") f:write("load\n") f:close()'
{ printf '%s\n' "$logging"; cat src/mytest.lua; } > "$work/lib/mytest.lua"
export LINKPY_CACHE_DIR=$cache
export LINKPY_TEST_LOAD_LOG=$log
export LUA_PATH="$work/lib/?.lua;;"
run() { (cd "$work" && "$main") > "$work/out" 2> "$work/err"; }
expect() {
    n=$(wc -l < "$log")
    echo "$1: $n load(s)"
    [ "$n" -eq "$2" ]
}
refused() {
    status=0
    run || status=$?
    cat "$work/err"
    [ "$status" -eq 1 ]
    grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$work/err"
}
shadow() { printf '%s\nlocal M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' "$logging"; }

run
run
expect "two runs of an unchanged program (check, linkstub, linkstub)" 3
LINKPY_CHECK_CACHE=0 run
expect "with LINKPY_CHECK_CACHE=0" 5

shadow > "$work/mytest.lua"
refused
expect "a shadowing module in the working directory" 6
refused
expect "the failure again, not stored" 7

rm "$work/mytest.lua"
run
run
expect "the shadowing module removed" 10

shadow > "$work/lib/mytest.lua"
refused
expect "divide() deleted" 11
