#!/bin/sh
# Set up what the three-language trace needs, in BUILD (default ./build):
#   BUILD/lua     the patched Lua, built position-independent, so that its VM
#                 can be linked into linkpy's linkstub as the callee
#   BUILD/pc      a pkg-config file that makes the linker build pick it up
#   BUILD/linker  a linker build tree with the patched CPython as the host
#                 Python and that Lua as the callee
# Needs the patched CPython: CPYTHON_BUILD (default ../build-cpython, from
# ../cpython-build.sh).  Touches neither submodule's working tree nor
# linker/dist.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(git -C "$here" rev-parse --show-toplevel)
build=${1:-${THREELANG_BUILD:-$here/build}}
python=${CPYTHON_BUILD:-$here/../build-cpython}/python
[ -x "$python" ] || { echo "no $python: run ../cpython-build.sh first" >&2; exit 1; }
mkdir -p "$build/lua" "$build/pc"
git -C "$repo/contrib/lua" archive bytecode-keyed-unwinding | tar -x -C "$build/lua"
make -C "$build/lua" -j"$(nproc)" TESTS="-g -fPIC" > "$build/lua-make.log" 2>&1
cat > "$build/pc/lua5.5.pc" <<PC
prefix=$build/lua
Name: Lua
Description: Lua 5.5 with bytecode-keyed unwinding, position-independent static library
Version: 5.5.1
Libs: -L\${prefix} -llua -lm -ldl
Cflags: -I\${prefix}
PC
export PKG_CONFIG_PATH="$build/pc"
cmake -S "$repo/linker" -B "$build/linker" -DPYTHON="$python" \
    -DLINKPY_DIST_DIR="$build/dist" -DLINKPY_BYREF_TESTS=OFF > "$build/cmake.log" 2>&1
cmake --build "$build/linker" -j"$(nproc)" > "$build/linker-make.log" 2>&1
echo "ready: $build"
