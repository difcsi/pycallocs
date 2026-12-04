#!/bin/sh
# Small demos of bytecode-keyed unwinding, one claim each.
#   ./demos.sh            list them
#   ./demos.sh NAME...    run them (or: all)
# Needs ./lua/lua-build.sh for the lua* ones, ./cpython-build.sh for the py*
# ones, ./gdb-build.sh for the *-any ones, ./threelang/setup.sh for three.
# Each demo prints the command it runs, so it can be repeated by hand.
cd "$(dirname "$0")" || exit 1
here=$PWD
py=${CPYTHON_BUILD:-$here/build-cpython}/python

say() { printf '\n\033[1m== %s\033[0m\n' "$*"; }
run() { printf '\033[2m$ %s\033[0m\n' "$*"; eval "$@"; }
frames() { grep -E '^#' | sed -E 's/^(#[0-9]+ +)0x[0-9a-f]+ in /\1/; s/ \([^)]*\.\.\.[^)]*\)/ (...)/'; }
gdbq='gdb -q -batch -ex "set breakpoint pending on" -ex "set filename-display basename" -ex "set print frame-arguments none"'

list() {
cat <<'EOF'
no interpreter needed
  mechanism   fake frames and fake bytecode: gdb follows them, backtrace() does not
  exceptions  why the Python view is in .debug_frame only: a C++ exception across the shim
Lua (stock gdb unless said)
  lua         Lua callers of a C function, through pcall
  lua-co      a coroutine's frames, then its resumer's
  lua-any     patched gdb: Lua frames below a plain library function (os.time)
Python (stock gdb unless said)
  py-before   the same stop without the transition: interpreter internals only
  py          Python callers of a C function: recursion, a generator, map()
  py-list     select a Python frame, list its source, look at its frame pointer
  py-any      patched gdb: Python frames below a plain builtin (os.getpid)
C calls Python
  c-py-before the same stop without the transition: the Python functions are missing
  c-py        a C program calls a Python function, which calls C back: C, Python, C (stock gdb)
all three
  three       C, Lua and Python frames in one stock-gdb backtrace, through linkpy
EOF
}

need() { [ -x "$1" ] || { echo "missing $1: run $2 first" >&2; return 1; }; }

demo() {
case $1 in
mechanism)
    say "The mechanism alone: fake interpreter frames, fake bytecode"
    run "./synthetic/run.sh 2>&1 | grep -v '^  #'" ;;
exceptions)
    say "Rules in .eh_frame: an exception thrown below the shim terminates"
    . ./constants.sh                    # as run.sh does, for the stand-alone shims
    python3 gencfi.py $FRAME $SPACE $TLS > cfi_gen.inc
    python3 gencfi.py $FRAME $SPACE $TLS $TLSVAR fmt=c > cfi_gen.h
    run "g++ -g -O2 -o exc_ehframe exc_ehframe.cpp shim.S && ./exc_ehframe 2>&1 | tail -3"
    say "Truth in .eh_frame, Python view in .debug_frame: it is caught"
    run "g++ -g -O2 -o exc_split exc_split.cpp transition.S && ./exc_split 2>&1 | tail -3" ;;
lua)
    need lua/build-lua/lua ./lua/lua-build.sh || return
    say "Stock gdb, stopped in a C function that Lua called"
    run "./lua/run.sh 2>&1 | frames" ;;
lua-co)
    need lua/build-lua/lua ./lua/lua-build.sh || return
    say "Stock gdb: a coroutine's functions, then those of the thread that resumed it"
    run "./lua/run.sh more.lua coroutine 2>&1 | frames" ;;
lua-any)
    need lua/build-lua/lua ./lua/lua-build.sh || return
    say "Patched gdb, stopped in os.time(): no transition call anywhere"
    run "./lua/luaframes.sh 2>&1 | frames" ;;
py-before)
    need "$py" ./cpython-build.sh || return
    say "Stock gdb, stopped in os.getpid(): what a backtrace shows today"
    run "$gdbq -ex 'break os_getpid' -ex run -ex bt --args $py anywhere.py builtin 2>&1 | frames | head -8" ;;
py)
    need "$py" ./cpython-build.sh || return
    say "Stock gdb, stopped in a C function that Python called through the transition"
    run "./run.sh 2>&1 | frames" ;;
py-list)
    need "$py" ./cpython-build.sh || return
    say "A Python frame can be selected: its source, and its _PyInterpreterFrame in r12"
    [ -f pyshim.so ] || ./run.sh > /dev/null 2>&1       # builds pyshim.so
    run "PYTHONPATH=. $gdbq -ex 'break c_function' -ex run -ex 'frame 5' -ex list -ex 'print/x \$r12' --args $py demo.py 2>&1 | grep -E '^#5|^[0-9]+[[:space:]]|^\\$'" ;;
py-any)
    need "$py" ./cpython-build.sh || return
    say "Patched gdb, stopped in os.getpid(): no transition call anywhere"
    run "./pyframes.sh 2>&1 | frames | head -12" ;;
c-py-before)
    need "$py" ./cpython-build.sh || return
    say "Stock gdb, a C program calls Python and Python calls C back: what a backtrace shows today"
    run "VARIANT=direct ./chost/run.sh 2>&1 | frames" ;;
c-py)
    need "$py" ./cpython-build.sh || return
    say "Stock gdb: a C program's main() calls Python, and Python calls C back"
    run "./chost/run.sh 2>&1 | frames" ;;
three)
    [ -d threelang/build/linker ] || { echo "missing threelang/build: run ./threelang/setup.sh first" >&2; return 1; }
    say "Stock gdb: C called from Lua called from Python, through linkpy"
    run "./threelang/run.sh 2>&1 | frames" ;;
all)
    for d in mechanism exceptions lua lua-co lua-any py-before py py-list py-any c-py-before c-py three; do demo $d; done ;;
*)  echo "unknown demo: $1" >&2; list; return 1 ;;
esac
}

[ $# -gt 0 ] || { list; exit 0; }
for d in "$@"; do demo "$d"; done
