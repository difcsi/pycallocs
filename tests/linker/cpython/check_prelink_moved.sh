#!/bin/sh
# $1 = the prelinked init_lib_dir main, $2 = its libinit.so. Both are copied
# into a fresh directory beside a beside.py of a different value; main must
# find that one, so the linkstub searched the directory it was loaded from.
set -e
main=$1
lib=$2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$main" "$tmp/main"
cp "$lib" "$tmp/libinit.so"
printf 'def value_beside():\n    return 7\n' > "$tmp/beside.py"
# An RPATH would beat LD_LIBRARY_PATH and load the build directory's library.
readelf -d "$tmp/main" | grep -q 'RUNPATH'
if readelf -d "$tmp/main" | grep -q '(RPATH)'; then
    printf '%s\n' "main has an RPATH"
    exit 1
fi
# From a neutral directory: a "." on sys.path must not find beside.py.
mkdir "$tmp/cwd"
cd "$tmp/cwd"
status=0
LD_LIBRARY_PATH=$tmp ../main > out || status=$?
cat out
[ "$status" -eq 1 ]
grep -q '^value_beside: 7$' out
printf 'prelink_moved passed\n'
