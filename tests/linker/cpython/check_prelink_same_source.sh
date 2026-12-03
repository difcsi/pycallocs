#!/bin/sh
# $1 = linkpygen, $2 = the struct_arg main, $3 = python|lua; run in that
# test's work directory with its environment (TEMPLATE_PATH,
# LINKSTUB_BUILD_CMD, INIT_DWARF_PATH, LD_AUDIT). The auditor's linkstub.cpp,
# kept in a fresh cache, and the one linkpygen writes for the same stub must be
# identical: one generator, two drivers. The #line directives carry the source
# locations the check found, so linkpygen searches as the auditor does. Python:
# $PWD/src (the work directory's symlink, which the auditor does not resolve)
# and the init library's directory. Lua: src/?.lua from the working directory,
# which both checks search first; an absolute --check-path would change the
# file names the locations carry.
set -e
gen=$1
main=$2
callee=$3
check=
if [ "$callee" = python ]; then
    check="--check-path $PWD/src"
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/cache"
LINKPY_CACHE_DIR=$tmp/cache "$main" > /dev/null
set -- "$tmp"/cache/*/linkstub.cpp
[ "$#" -eq 1 ] || { printf '%s\n' "expected one cache entry, got $#"; exit 1; }
[ -f "$1" ] || { printf '%s\n' "no linkstub.cpp in the cache"; exit 1; }
"$gen" --callee "$callee" --init "$INIT_DWARF_PATH" --template "$TEMPLATE_PATH" \
    --build-cmd "$LINKSTUB_BUILD_CMD" --init-dir "$(dirname "$INIT_DWARF_PATH")" \
    $check --keep-source "$tmp/linkstub.cpp" -o "$tmp/libinit.so"
cmp "$1" "$tmp/linkstub.cpp"
printf 'prelink_same_source passed\n'
