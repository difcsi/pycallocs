#!/bin/sh
# What a uniqtype runtime exports of the core it links statically: only the
# linkpy_uq_* C ABI. Anything else would bind, with two runtimes in one
# process, to the first one's copy. Weak symbols (inline and template code)
# are left out: their copies are the same code.
leaked=$(readelf -sW "$@" 2>/dev/null \
    | awk '$5 == "GLOBAL" && $6 == "DEFAULT" && $7 != "UND" { print $8 }' | grep -v '^linkpy_uq_')
if [ -n "$leaked" ]; then
    printf 'exported: %s\n' $leaked
    exit 1
fi
printf 'ok\n'
