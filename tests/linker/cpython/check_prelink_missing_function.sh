#!/bin/sh
# Run from the fixture's work directory (its src). $1 = linkpygen, $2 = the simple_divide stub library, $3 = the Python
# template, $4 = the linkstub build command. Its fixture's mytest.py has no
# divide(): the build is refused with the auditor's diagnostic and leaves no
# file at -o; --no-check builds it anyway; an interpreter the check cannot
# run refuses the build too.
set -e
gen=$1
init=$2
template=$3
cmd=$4
src=src
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/src"
cp "$src"/*.py "$tmp/src/"
printf 'def phelloworld():\n    return 1\n' > "$tmp/src/mytest.py"
run() {
    "$gen" --callee python --init "$init" --template "$template" --build-cmd "$cmd" \
        -o "$tmp/out/libinit.so" "$@" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
}
mkdir "$tmp/out"

status=0
run --check-path "$tmp/src"
[ "$status" -eq 1 ]
grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$tmp/err"
grep -q '^linkpy: ERROR: refusing to load libinit\.so' "$tmp/err"
[ ! -e "$tmp/out/libinit.so" ]

status=0
run --check-path "$tmp/src" --no-check
[ "$status" -eq 0 ]
[ -e "$tmp/out/libinit.so" ]
rm "$tmp/out/libinit.so"

status=0
LINKPY_PYTHON=/nonexistent/python run --check-path "$tmp/src"
[ "$status" -eq 1 ]
grep -q 'the check .* did not finish' "$tmp/err"
[ ! -e "$tmp/out/libinit.so" ]
