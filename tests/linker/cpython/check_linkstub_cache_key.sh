#!/bin/sh
# $1 = a linkpy test binary. The cache key must cover the prebuilt marshaller
# the build command links (linker/linkstub.cmake): rebuild it and the next
# process compiles again. The object is larger than the key hashes by
# content, so it is keyed by path, size and modification time; a rebuild is
# a new modification time. Entries older than the eviction age disappear when
# a new one is stored.
set -e
main=$1
here=$(cd "$(dirname "$0")" && pwd)
cache=$(mktemp -d)
work=$(mktemp -d)
trap 'rm -rf "$cache" "$work"' EXIT
obj=$(echo "$LINKSTUB_BUILD_CMD" | tr ' ' '\n' | grep '/pycpputils\.cpp\.o$' | head -1)
[ -n "$obj" ] || { echo "the build command links no prebuilt pycpputils.cpp.o"; exit 1; }
cp "$obj" "$work/pycpputils.cpp.o"
touch -d '2 hours ago' "$work/pycpputils.cpp.o"
cmd=$(echo "$LINKSTUB_BUILD_CMD" | sed "s|$obj|$work/pycpputils.cpp.o|")
export LINKPY_CACHE_DIR=$cache
export LINKPY_TEST_COMPILE_LOG=$cache/compiles.log
export LINKSTUB_BUILD_CMD="sh $here/logged_build.sh $cmd"
"$main" > /dev/null
mkdir -p "$cache/0000000000000000000000000000000000000000000000000000000000000000"
touch -d '40 days ago' "$cache/0000000000000000000000000000000000000000000000000000000000000000/liblinkstub.so" \
    "$cache/0000000000000000000000000000000000000000000000000000000000000000"
touch "$work/pycpputils.cpp.o"
"$main" > /dev/null
n=$(wc -l < "$cache/compiles.log")
echo "compiler invocations after rebuilding the marshaller object: $n"
[ "$n" -eq 2 ]
if [ -e "$cache/0000000000000000000000000000000000000000000000000000000000000000" ]; then
    echo "stale entry not evicted"; exit 1
fi
echo "stale entry evicted"
