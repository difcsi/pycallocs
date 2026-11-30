#!/bin/sh
# $@ = a linkpy test's command, run in that test's environment. Its linkstub's
# JIT compile must load the precompiled header the build command pre-includes
# (linker/linkstub.cmake). GCC skips a precompiled header whose options do not
# match the compile's without failing, and the compile is then as slow as one
# that parses every header: this is where that shows.
set -e
here=$(cd "$(dirname "$0")" && pwd)
case "$LINKSTUB_BUILD_CMD" in
    *"-include "*) ;;
    *) echo "the build command pre-includes no header"; exit 1 ;;
esac
cache=$(mktemp -d)
trap 'rm -rf "$cache"' EXIT
export LINKPY_CACHE_DIR=$cache
export LINKPY_TEST_PCH_LOG=$cache/pch.log
export LINKSTUB_BUILD_CMD="sh $here/pch_build.sh $LINKSTUB_BUILD_CMD"
if ! "$@" > /dev/null; then
    echo "the test failed; the compiler said:"
    grep -v '^\.' "$LINKPY_TEST_PCH_LOG" | tail -20
    exit 1
fi
if grep -q '^! .*\.gch$' "$LINKPY_TEST_PCH_LOG"; then
    echo "precompiled header used: $(grep -m1 '^! .*\.gch$' "$LINKPY_TEST_PCH_LOG" | cut -c3-)"
else
    echo "the compile did not use a precompiled header:"
    grep -v '^\.' "$LINKPY_TEST_PCH_LOG" | tail -20
    exit 1
fi
