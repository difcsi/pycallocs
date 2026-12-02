#!/bin/sh
# Build the patched gdb: gdb 17.1 plus the three patches in gdb-patches/.
# Usage: ./gdb-build.sh [DIR]      (default: <repo>/contrib/gdb)
#
# contrib/gdb is a submodule: the pycallocs-python-frames branch of
# https://github.com/difcsi/binutils-gdb (the gdb-17.1-release tag plus those
# three commits), fetched shallowly.  This checks it out if need be and
# builds it in DIR/build-pycallocs.  Another DIR is cloned from the fork, or,
# with GDB_FROM_PATCHES set, from sourceware at the release tag with the
# patches applied; a DIR that exists already is built as it stands.
# The result is DIR/build-pycallocs/gdb/gdb; run it with
#   --data-directory=DIR/build-pycallocs/gdb/data-directory
# or point run.sh at it with GDB="... --data-directory=...".
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(git -C "$here" rev-parse --show-toplevel)
dir=${1:-$repo/contrib/gdb}
if [ ! -e "$dir/.git" ]; then
    if [ -n "$GDB_FROM_PATCHES" ]; then
        git clone --depth 1 --branch gdb-17.1-release \
            https://sourceware.org/git/binutils-gdb.git "$dir"
        git -C "$dir" checkout -q -b pycallocs-python-frames
        git -C "$dir" am "$here"/gdb-patches/*.patch
    elif [ "$dir" = "$repo/contrib/gdb" ]; then
        git -C "$repo" submodule update --init contrib/gdb
    else
        git clone --depth 4 --branch pycallocs-python-frames \
            https://github.com/difcsi/binutils-gdb.git "$dir"
    fi
fi
# Like Ubuntu's own gdb, it finds distro debug symbols: installed -dbg/-dbgsym
# packages in /usr/lib/debug (the default would be /usr/local/lib/debug), and
# with --with-debuginfod (needs libdebuginfod-dev) the rest on demand.
set -- --disable-binutils --disable-ld --disable-gas \
    --disable-gprof --disable-gprofng --disable-gold --disable-sim \
    --disable-nls --disable-werror --without-guile --with-debuginfod \
    --with-separate-debug-dir=/usr/lib/debug \
    --with-python="${PYTHON:-/usr/bin/python3}" \
    CFLAGS=-O2 CXXFLAGS=-O2
# A tree configured with other options is rebuilt from scratch: the
# subdirectories' own configure results would otherwise be kept.
if [ -f "$dir/build-pycallocs/configure.args" ] &&
   [ "$(cat "$dir/build-pycallocs/configure.args")" != "$*" ]; then
    rm -rf "$dir/build-pycallocs"
elif [ -f "$dir/build-pycallocs/Makefile" ] &&
     [ ! -f "$dir/build-pycallocs/configure.args" ]; then
    rm -rf "$dir/build-pycallocs"    # configured before configure.args was kept
fi
mkdir -p "$dir/build-pycallocs"
cd "$dir/build-pycallocs"
if [ ! -f Makefile ]; then
    ../configure "$@" > configure.log 2>&1
    echo "$*" > configure.args
fi
make -j"${JOBS:-$(nproc)}" MAKEINFO=true > make.log 2>&1
echo "built $dir/build-pycallocs/gdb/gdb"
