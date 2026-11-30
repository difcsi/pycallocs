#!/bin/sh
# Export the patched CPython from the submodule's bytecode-keyed-unwinding
# branch and build it, without touching the submodule's working tree.
# Usage: ./cpython-build.sh [BUILD_DIR]      (default: ./build-cpython)
# Environment: CPYTHON_BRANCH, CPYTHON_CONFIGURE_ARGS (e.g. --with-pydebug).
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=${1:-${CPYTHON_BUILD:-$here/build-cpython}}
src=$(git -C "$here" rev-parse --show-toplevel)/contrib/cpython
branch=${CPYTHON_BRANCH:-bytecode-keyed-unwinding}
mkdir -p "$build"
git -C "$src" archive "$branch" | tar -x -C "$build"
cd "$build"
./configure CFLAGS=-fPIC ${CPYTHON_CONFIGURE_ARGS:-} > configure.log 2>&1
make -j"$(nproc)" > make.log 2>&1
echo "built $build/python"
