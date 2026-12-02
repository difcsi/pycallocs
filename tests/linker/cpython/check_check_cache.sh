#!/bin/sh
# $1 = the simple_divide test binary, run from its work directory, beside a
# copy of its modules and with an empty PYTHONPATH directory. The check runs
# through an interpreter that logs its starts: an unchanged program starts it
# once (LINKPY_CHECK_CACHE=0 starts it again); a module that shadows mytest
# afterwards, earlier on the path or as a package beside it, is caught; and a
# failed check is not stored.
set -e
main=$1
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
mkdir "$work/src" "$work/early"
cp src/*.py "$work/src/"
log=$work/python.log
: > "$log"
printf '#!/bin/sh\necho start >> "%s"\nexec "%s" "$@"\n' "$log" "$LINKPY_TEST_PYTHON" > "$work/python"
chmod +x "$work/python"
export LINKPY_CACHE_DIR=$cache
export LINKPY_PYTHON=$work/python
export PYTHONPATH=$work/early
run() { (cd "$work" && "$main") > "$work/out" 2> "$work/err"; }
expect() {
    n=$(wc -l < "$log")
    echo "$1: $n interpreter start(s)"
    [ "$n" -eq "$2" ]
}
refused() {
    status=0
    run || status=$?
    cat "$work/err"
    [ "$status" -eq 1 ]
    grep -q '^linkpy: ERROR: mytest\.divide .*: module mytest has no function divide$' "$work/err"
}

run
run
expect "two starts of an unchanged program" 1
LINKPY_CHECK_CACHE=0 run
expect "with LINKPY_CHECK_CACHE=0" 2

printf 'def phelloworld():\n    return 1\n' > "$work/early/mytest.py"
refused
expect "a shadowing module in PYTHONPATH" 3
refused
expect "the failure again, not stored" 4

rm "$work/early/mytest.py"
run
run
expect "the shadowing module removed" 5

mkdir "$work/src/mytest"
printf 'def phelloworld():\n    return 1\n' > "$work/src/mytest/__init__.py"
refused
expect "a shadowing package beside the module" 6
