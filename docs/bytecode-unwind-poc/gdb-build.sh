#!/bin/sh
# Build the patched gdb: gdb 17.1 plus gdb-patches/.
# Usage: ./gdb-build.sh [DIR]      (default: <repo>/contrib/gdb)
#
# DIR is cloned from sourceware at the gdb-17.1-release tag and the patches
# are applied on a branch, unless it already exists (then it is built as it
# stands).  The result is DIR/build-pycallocs/gdb/gdb; run it with
#   --data-directory=DIR/build-pycallocs/gdb/data-directory
# or point run.sh at it with GDB="... --data-directory=...".
set -e
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$(git -C "$here" rev-parse --show-toplevel)/contrib/gdb}
if [ ! -d "$dir/.git" ]; then
    git clone --depth 1 --branch gdb-17.1-release \
        https://sourceware.org/git/binutils-gdb.git "$dir"
    git -C "$dir" checkout -q -b pycallocs-python-frames
    git -C "$dir" am "$here"/gdb-patches/*.patch
fi
mkdir -p "$dir/build-pycallocs"
cd "$dir/build-pycallocs"
[ -f Makefile ] || ../configure --disable-binutils --disable-ld --disable-gas \
    --disable-gprof --disable-gprofng --disable-gold --disable-sim \
    --disable-nls --disable-werror --without-guile \
    --with-python="${PYTHON:-/usr/bin/python3}" \
    CFLAGS=-O2 CXXFLAGS=-O2 > configure.log 2>&1
make -j"$(nproc)" MAKEINFO=true > make.log 2>&1
echo "built $dir/build-pycallocs/gdb/gdb"
