#!/bin/sh
# $1 = linkpytypes, $2 = the C compiler, $3 = linkpy.h's directory.
# What linkpytypes makes of the type hints in a Python module, and what it leaves out.
set -e
tool=$1
cc=$2
include=$3
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
lib="$tmp/the lib's types"
mkdir "$tmp/a dir" "$lib" "$tmp/tmp"
export TMPDIR="$tmp/tmp"
m="$tmp/a dir/app.py"
out="$tmp/a dir/app.py-types.so"
cat > "$lib/lib.types.py.h" <<'END'
#include <stdlib.h>
#include "linkpy.h"
struct in { const char *s; };
struct out { int n; };
struct methods { int (*go)(int n); };
typedef struct out App(struct in i);
typedef struct in In;
typedef struct methods Obj;
typedef int Number;
END

fail() { echo "$*"; exit 1; }
status=0
run() { # file, more arguments
    file=$1
    shift
    status=0
    CC=$cc "$tool" -I "$lib" -I "$include" "$file" -o "$out" "$@" > "$tmp/out" 2> "$tmp/err" || status=$?
}
hinted() { # the module's text, more arguments
    printf '%s\n' "$1" > "$m"
    shift
    run "$m" "$@"
}
written() { # the header's text: the descriptions
    printf '#include "lib.types.py.h"\n%s\n' "$1" > "$tmp/app.py.h"
    run "$tmp/app.py.h" --print
    [ "$status" -eq 0 ] || { cat "$tmp/err"; fail "exit $status for: $1"; }
    grep '	' "$tmp/out"
}
same() { # case, module, header
    want=$(written "$3")
    hinted "$2" --print
    [ "$status" -eq 0 ] || { cat "$tmp/err"; fail "$1: exit $status"; }
    got=$(grep '	' "$tmp/out")
    [ -n "$got" ] && [ "$got" = "$want" ] || { cat "$tmp/out" "$tmp/err"; fail "$1: '$got' is not '$want'"; }
    [ ! -s "$tmp/err" ] || { cat "$tmp/err"; fail "$1: messages"; }
}
skipped() { # case, module, message: 'kept' is still there
    hinted "$2
def kept(n: int) -> int: ..." --print
    [ "$status" -eq 0 ] || { cat "$tmp/err"; fail "$1: exit $status"; }
    grep -q "^linkpytypes: app\.py: $3\$" "$tmp/err" || { cat "$tmp/err"; fail "$1: another message"; }
    [ "$(wc -l < "$tmp/err")" -eq 1 ] || { cat "$tmp/err"; fail "$1: more messages"; }
    [ "$(grep '	' "$tmp/out")" = 'kept	(i4,)i4' ] || { cat "$tmp/out"; fail "$1: names"; }
}

app='extern App app;'
same 'a named type' 'from lib.types import App
app: App = make()' "$app"
same 'under another name' 'from lib.types import App as A
app: A = make()' "$app"
same 'by its module' 'import lib.types
app: lib.types.App = make()' "$app"
same "by its module's other name" 'import lib.types as t
app: t.App' "$app"
same "by its module's package" 'from lib import types
app: types.App' "$app"
same 'in quotes' 'from lib.types import App
app: "App" = make()' "$app"
same 'for type checkers' 'from __future__ import annotations
from typing import TYPE_CHECKING
if TYPE_CHECKING:
    from lib.types import App
app: App = make()' "$app"
same 'imported twice' 'try:
    from other.types import App
except ImportError:
    from lib.types import App
app: App = make()' "$app"
same 'an object' 'from lib.types import Obj
thing: Obj = make()' 'extern struct methods thing;'

same 'plain types' 'from lib.types import In
def f(i: In, n: int, x: float, b: bool, s: str) -> None: ...' \
    'extern void f(struct in i, int n, double x, _Bool b, const char *s);'
same 'no parameters' 'def f() -> "int": ...' 'extern int f(void);'
same 'only by position' 'def f(a: int, /, b: int = 3) -> int: ...' 'extern int f(int a, int b);'
same 'a function that is returned' 'from lib.types import App
def make(n: int) -> App: ...' 'extern App *make(int n);'
same 'classes of the module' 'class Inner:
    a: int
class Point:
    x: float
    inner: Inner
def f(p: Point) -> Point: ...
def g(p: Point) -> int: ...' \
    'struct Inner { int a; }; struct Point { double x; struct Inner inner; };
extern struct Point f(struct Point p); extern int g(struct Point p);'
same 'a parameter that C has a word for' 'def f(register: int, exit: int) -> int: ...' 'extern int f(int a, int b);'
same 'data' 'import os
VERSION: str = "1"
where: os.PathLike = None
n = 3
def f() -> None: ...' 'extern void f(void);'

# The module is read, not run.
hinted "open('$tmp/ran', 'w')
raise SystemExit(3)
def f() -> int: ..."
[ "$status" -eq 0 ] && [ ! -e "$tmp/ran" ] || { cat "$tmp/err"; fail 'the module ran'; }
[ "$(ls "$tmp/a dir")" = 'app.py
app.py-types.so' ] || fail "beside the module: $(ls "$tmp/a dir")"

# Its header counts, whatever the hints are.
printf 'extern long f(long n);\n' > "$m.h"
hinted 'def f(n: int) -> int: ...' --print
[ "$(cat "$tmp/out")" = 'f	(i8,)i8' ] || { cat "$tmp/out" "$tmp/err"; fail 'a header beside the module'; }
hinted 'def f(' --print
[ "$status" -eq 0 ] || fail 'a header beside a module with an error'
rm "$m.h"

# A module of the same name as one that its hints are of.
mkdir "$tmp/shop"
printf 'from lib.types import App\napp: App = 1\n' > "$tmp/shop/lib.types.py"
run "$tmp/shop/lib.types.py" --print
[ "$status" -eq 0 ] && grep -q '^app	' "$tmp/out" || { cat "$tmp/err"; fail 'a module of the same name'; }

lib_re='.*/lib\.types\.py\.h'
skipped 'a parameter without a hint' 'def f(a: int, x) -> int: ...' "f: parameter 'x' has no hint"
skipped 'a result without a hint' 'def f(a: int): ...' 'f: no hint for its result'
skipped 'more parameters' 'def f(*a: int) -> int: ...' 'f: takes \*args, \*\*kwargs or parameters by name'
skipped 'text as a result' 'def f() -> str: ...' "f: the result 'str' has no C type"
skipped 'a list' 'def f(a: list[int]) -> int: ...' "f: parameter 'a': 'list\[int\]' has no C type"
skipped 'a coroutine' 'async def f() -> int: ...' "f: the result of an 'async def' has no C type"
skipped 'no typedef' 'from lib.types import Stream
log: Stream = 1' "log: $lib_re has no typedef 'Stream'"
skipped 'no typedef for a parameter' 'from lib.types import Stream
def f(s: Stream) -> int: ...' "f: parameter 's': $lib_re has no typedef 'Stream'"
skipped 'no header' 'from other.types import X
def f(s: X) -> int: ...' "f: parameter 's': no other\.types\.py\.h for 'X'"
skipped 'neither' 'from lib.types import Number
n: Number = 1' 'n: is neither a function nor a struct of functions'
skipped 'a word of C' 'def double(a: int) -> int: ...' 'double: cannot be declared in C'
skipped 'a name that a header has' 'from lib.types import In
def f(i: In) -> str: ...' "f: the result 'str' has no C type"
hinted 'from lib.types import In
def exit(i: In) -> int: ...
def kept(i: In) -> int: ...' --print
[ "$status" -eq 0 ] && grep -q '^linkpytypes: app\.py: exit: cannot be declared in C$' "$tmp/err" && grep -q '^kept	' "$tmp/out" \
    || { cat "$tmp/out" "$tmp/err"; fail 'a name of an included header'; }
hinted 'class P:
    s: str
def f(p: P) -> P: ...
def kept(p: P) -> int: ...' --print
[ "$status" -eq 0 ] && grep -q '^linkpytypes: app\.py: f: ' "$tmp/err" && grep -q '^kept	' "$tmp/out" \
    || { cat "$tmp/out" "$tmp/err"; fail 'a struct that cannot be a result'; }

refused() { # case, message
    [ "$status" -eq 1 ] || fail "$1: exit $status"
    grep -q "$2" "$tmp/err" || { cat "$tmp/err"; fail "$1: another message"; }
    [ ! -e "$out" ] || fail "$1: a library is left"
}
hinted 'def f(x): ...
def g() -> str: ...
app = f'
refused 'nothing left' '^linkpytypes: .*app\.py declares nothing'
grep -q "f: parameter 'x'" "$tmp/err" && grep -q "g: the result" "$tmp/err" && grep -q "app: no hint" "$tmp/err" || { cat "$tmp/err"; fail 'why nothing is left'; }
hinted 'x = 1
def f('
refused 'not Python' 'app\.py:2: '
LINKPY_PYTHON=/nonexistent hinted 'def f() -> int: ...'
refused 'no Python' '/nonexistent'
rm "$m"
run "$m"
refused 'no module' 'cannot read '
[ -z "$(ls -A "$tmp/tmp")" ] || fail "left behind: $(ls -A "$tmp/tmp")"
echo ok
