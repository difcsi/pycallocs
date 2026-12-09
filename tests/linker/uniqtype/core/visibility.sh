#!/bin/sh
# What a uniqtype runtime exports of the core it links statically: only the
# linkpy_uq_* C ABI. Anything else would bind, with two runtimes in one
# process, to the first one's copy. Weak symbols (inline and template code)
# are left out: their copies are the same code.
# Usage: visibility.sh [-a <regex>] <object>...; -a allows the names it
# matches too (the embedded CPython's API, which its extension modules bind to).
allow='^$'
if [ "$1" = -a ]; then
    allow=$2
    shift 2
fi
leaked=$(readelf -sW "$@" 2>/dev/null \
    | awk '$5 == "GLOBAL" && $6 == "DEFAULT" && $7 != "UND" { print $8 }' \
    | grep -v '^linkpy_uq_' | grep -Ev "$allow" | sort -u)
if [ -n "$leaked" ]; then
    printf 'exported: %s\n' $leaked
    exit 1
fi
printf 'ok\n'
