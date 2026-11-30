#!/bin/sh
# Build the patched gdb: gdb 17.1 plus the three patches in gdb-patches/.
# Usage: ./gdb-build.sh [DIR]      (default: <repo>/contrib/gdb)
#
# DIR is cloned from the fork, https://github.com/difcsi/binutils-gdb, at its
# pycallocs-python-frames branch (the gdb-17.1-release tag plus those three
# commits), unless it already exists; then it is built as it stands.  With
# GDB_FROM_PATCHES set it is cloned from sourceware at the release tag and
# the patches are applied instead.  The result is
# DIR/build-pycallocs/gdb/gdb; run it with
#   --data-directory=DIR/build-pycallocs/gdb/data-directory
# or point run.sh at it with GDB="... --data-directory=...".
set -e
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$(git -C "$here" rev-parse --show-toplevel)/contrib/gdb}
if [ ! -d "$dir/.git" ]; then
    if [ -n "$GDB_FROM_PATCHES" ]; then
        git clone --depth 1 --branch gdb-17.1-release \
            https://sourceware.org/git/binutils-gdb.git "$dir"
        git -C "$dir" checkout -q -b pycallocs-python-frames
        git -C "$dir" am "$here"/gdb-patches/*.patch
    else
        git clone --depth 4 --branch pycallocs-python-frames \
            https://github.com/difcsi/binutils-gdb.git "$dir"
    fi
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
