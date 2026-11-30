#!/bin/sh
# Export the Lua fork from contrib/lua, apply the unwinding change and build
# it, without touching the submodule's working tree.
# Usage: ./lua-build.sh [BUILD_DIR]      (default: ./build-lua)
# Uses the bytecode-keyed-unwinding branch of contrib/lua when it exists,
# otherwise the submodule's HEAD plus ../lua-unwind.patch.
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=${1:-${LUA_BUILD:-$here/build-lua}}
src=$(git -C "$here" rev-parse --show-toplevel)/contrib/lua
mkdir -p "$build"
if git -C "$src" rev-parse -q --verify bytecode-keyed-unwinding > /dev/null; then
    git -C "$src" archive bytecode-keyed-unwinding | tar -x -C "$build"
else
    git -C "$src" archive HEAD | tar -x -C "$build"
    (cd "$build" && patch -s -p1 < "$here/../lua-unwind.patch")
fi
make -C "$build" -j"$(nproc)" TESTS=-g > "$build/make.log" 2>&1
echo "built $build/lua"
