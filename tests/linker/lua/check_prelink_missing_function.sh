#!/bin/sh
# $1 = linkpygen, $2 = the simple_divide stub library, $3 = the Lua template,
# $4 = the linkstub build command, $5 = Lua's LUA_VERSUFFIX; $PWD holds the
# fixture's src. With a mytest.lua that has no divide(), the build is refused
# with the auditor's diagnostic and leaves no file at -o; --no-check builds it
# anyway. A versioned LUA_PATH does not hide the --check-path directories.
set -e
gen=$1
init=$2
template=$3
cmd=$4
versuffix=$5
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/src" "$tmp/out"
cp src/*.lua "$tmp/src/"
printf 'local M = {}\nfunction M.multiply(a, b) return a * b end\nreturn M\n' > "$tmp/src/mytest.lua"
# From elsewhere (the check searches ./src and ./): the copy is found through
# --check-path only.
run() {
    (cd "$tmp/out" && "$gen" --callee lua --init "$init" --template "$template" --build-cmd "$cmd" \
        -o "$tmp/out/libinit.so" "$@") 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
}

status=0
run --check-path "$tmp/src"
[ "$status" -eq 1 ]
grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$tmp/err"
grep -q '^linkpy: ERROR: refusing to load libinit\.so: 1 of 1 Lua function(s) missing$' "$tmp/err"
[ ! -e "$tmp/out/libinit.so" ]

status=0
run --check-path "$tmp/src" --no-check
[ "$status" -eq 0 ]
[ -e "$tmp/out/libinit.so" ]
rm "$tmp/out/libinit.so"

mkdir "$tmp/good"
cp src/mytest.lua "$tmp/good/"
status=0
(export "LUA_PATH$versuffix=/nonexistent/?.lua;;"; run --check-path "$tmp/good"; exit "$status") || status=$?
[ "$status" -eq 0 ]
[ -e "$tmp/out/libinit.so" ]
