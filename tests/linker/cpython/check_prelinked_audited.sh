#!/bin/sh
# $1 = the prelinked test binary. Run under the auditor with a fresh cache
# directory: the auditor substituting its own linkstub leaves a compiled
# liblinkstub.so in the cache; a run on the prelinked library would not.
set -e
main=$1
cache=$(mktemp -d)
trap 'rm -rf "$cache"' EXIT
export LINKPY_CACHE_DIR=$cache
"$main" > /dev/null
n=$(find "$cache" -name liblinkstub.so | wc -l)
echo "cached linkstubs: $n"
[ "$n" -eq 1 ]
