#!/bin/sh
# What a uniqtype runtime exports of the core it links statically: only the
# linkpy_uq_* C ABI. Anything else would bind, with two runtimes in one
# process, to the first one's copy. Weak symbols (inline and template code)
# are left out: their copies are the same code.
# Usage: visibility.sh [-h] [-r <name>]... [-a <regex>] [-n <regex>] <object>...;
# -a allows the names it matches too (the embedded CPython's API, which its
# extension modules bind to). -h is for a host module: not even the C ABI,
# whose copy there is not the callee runtime's. -r names a symbol that must
# be exported (a runtime's own part of the C ABI, which a host looks up). -n
# refuses a DT_NEEDED it matches (a host module's interpreter library, which
# the host interpreter has).
abi='^linkpy_uq_'
if [ "$1" = -h ]; then
    abi='^$'
    shift
fi
required=
while [ "$1" = -r ]; do
    required="$required $2"
    shift 2
done
allow='^$'
if [ "$1" = -a ]; then
    allow=$2
    shift 2
fi
needed='^$'
if [ "$1" = -n ]; then
    needed=$2
    shift 2
fi
linked=$(readelf -dW "$@" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p' | grep -E "$needed")
if [ -n "$linked" ]; then
    printf 'needed: %s\n' $linked
    exit 1
fi
exported=$(readelf -sW "$@" 2>/dev/null \
    | awk '$5 == "GLOBAL" && $6 == "DEFAULT" && $7 != "UND" { print $8 }' | sort -u)
leaked=$(printf '%s\n' $exported | grep -Ev "$abi" | grep -Ev "$allow")
if [ -n "$leaked" ]; then
    printf 'exported: %s\n' $leaked
    exit 1
fi
for r in $required; do
    if ! printf '%s\n' $exported | grep -qx "$r"; then
        printf 'not exported: %s\n' "$r"
        exit 1
    fi
done
printf 'ok\n'
