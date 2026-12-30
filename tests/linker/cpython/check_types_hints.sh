#!/bin/sh
# $1 = linkpytypes, $2 = the C compiler, $3 = linkpy.h's directory, $4 = its Python.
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

mkdir -p "$tmp/path/lib"
echo 'raise SystemExit(3)' > "$tmp/path/lib/types.py"
export PYTHONPATH="$tmp/path"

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
same 'two types of a header' 'from lib.types import In, Number
def f(i: In, n: Number, j: In) -> Number: ...' 'extern int f(struct in i, int n, struct in j);'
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
same 'a class that the program has as a struct' 'from lib.types import In
class out:
    n: int
class pair:
    b: bool
    o: out
def f(i: In, o: out) -> pair: ...
def g(o: out) -> int: ...' 'struct pair { _Bool b; struct out o; };
extern struct pair f(struct in i, struct out o); extern int g(struct out o);'
same 'a class with a base' 'from typing import ClassVar, Generic, TypeVar
T = TypeVar("T")
class Base(Generic[T]):
    x: int
    kind: ClassVar[int] = 1
class Derived(Base[int]):
    y: int
def f(d: Derived) -> int: ...' 'struct Derived { int x; int y; }; extern int f(struct Derived d);'

# What a name is bound to last, or in the branch that counts.
same 'a hint for a wrapped function' 'from lib.types import App
def app(environ, start): ...
app: App = wrap(app)' "$app"
same 'a function that is wrapped' 'def f(a: int) -> int: ...
f = wrap(f)' 'extern int f(int a);'
same 'a hint before the value' 'from lib.types import App
app: App
app = make()' "$app"
same 'a class as a fallback' 'try:
    from lib.types import App
except ImportError:
    class App: ...
app: App = make()' "$app"
same 'an import that may fail' 'from contextlib import suppress
with suppress(ImportError):
    from lib.types import App
app: App = make()' "$app"
same 'for type checkers or not' 'from typing import TYPE_CHECKING
if TYPE_CHECKING:
    def f(a: int) -> int: ...
else:
    def f(a: float) -> int: ...' 'extern int f(int a);'
same 'both branches the same' 'if x:
    def f(a: int) -> int: return 1
else:
    def f(a: int) -> int: return 2' 'extern int f(int a);'
same 'no longer there' 'def f(a: int) -> int: ...
def g(a: int) -> int: ...
def h(a: int) -> int: ...
def i(a: int) -> int: ...
del f
class g: ...
from other import h' 'extern int i(int a);'
same 'not when imported' 'def f(a: int) -> int: ...
if __name__ == "__main__":
    def f(a: float) -> float: ...' 'extern int f(int a);'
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
skipped 'text as a result' 'def f() -> str: ...' "f: the result: 'str' has no C type"
skipped 'a list' 'def f(a: list[int]) -> int: ...' "f: parameter 'a': 'list\[int\]' has no C type"
skipped 'two functions' 'import sys
if sys.version_info >= (3, 11):
    def f(a: int) -> int: ...
else:
    def f(a: float) -> float: ...' 'f: is defined in several ways'
skipped 'an import or a function' 'try:
    from fast import f
except ImportError:
    def f(a: float) -> float: ...' 'f: is defined in several ways'
for base in TypedDict NamedTuple; do
    skipped "a $base" "from typing import $base
class P($base):
    x: int
def f(p: P) -> int: ..." "f: parameter 'p': class 'P': its base '$base' is no class of this module"
done
skipped 'a word of C as a type' 'from lib.types import short
def f(a: short) -> int: ...' "f: parameter 'a': $lib_re has no typedef 'short'"
skipped 'a coroutine' 'async def f() -> int: ...' "f: the result of an 'async def' has no C type"
skipped 'no typedef' 'from lib.types import Stream
log: Stream = 1' "log: $lib_re has no typedef 'Stream'"
skipped 'no typedef for a parameter' 'from lib.types import Stream
def f(s: Stream) -> int: ...' "f: parameter 's': $lib_re has no typedef 'Stream'"
skipped 'no header' 'from other.types import X
def f(s: X) -> int: ...' "f: parameter 's': no other\.types\.py\.h for 'X'"
skipped 'neither' 'from lib.types import Number
n: Number = 1' 'n: is neither a function nor a struct of functions'
skipped 'a word of C' 'def double(a: int) -> int: ...' 'double: C has another meaning for this name'
for members in 'n: float' 'm: int' 'n: int
    m: int'; do
    skipped 'a class that is another struct of the program' "from lib.types import In
class out:
    $members
def f(i: In, o: out) -> int: ..." "f: class 'out' has other members than the program's struct"
done
skipped 'one inside a class' 'from lib.types import In
class out:
    n: float
class pair:
    o: out
def f(i: In, p: pair) -> int: ...' "f: class 'out' has other members than the program's struct"
skipped 'a name that the program has' 'from lib.types import In, App
In: App = 1' 'In: C has another meaning for this name'
skipped 'a name that C cannot spell' 'def größe(a: int) -> int: ...' 'größe: cannot be declared in C'
skipped 'a member that it cannot' 'class P:
    größe: int
def f(p: P) -> int: ...' 'f: cannot be declared in C'
skipped 'a name that a header has' 'from lib.types import In
def f(i: In) -> str: ...' "f: the result: 'str' has no C type"
# A struct of the program counts for every function, whatever comes first.
hinted 'from lib.types import In, App
class out:
    n: float
def f(o: out) -> int: ...
app: App = 1
def kept(i: In) -> int: ...' --print
[ "$(cat "$tmp/err")" = "linkpytypes: app.py: f: class 'out' has other members than the program's struct" ] \
    && grep -q '^app	' "$tmp/out" && grep -q '^kept	' "$tmp/out" || { cat "$tmp/err"; fail 'a class before the header'; }
hinted 'class A:
    b: "B"
    c: list[int]
class B:
    a: A
def f(b: A) -> int: ...
def g(b: B) -> int: ...
def kept(n: int) -> int: ...'
[ "$status" -eq 0 ] && [ "$(grep -c "class 'A': 'list\[int\]' has no C type" "$tmp/err")" -eq 2 ] || { cat "$tmp/err"; fail 'classes in a circle'; }
hinted 'from lib.types import In
def exit(i: In) -> int: ...
def kept(i: In) -> int: ...' --print
[ "$status" -eq 0 ] && grep -q '^linkpytypes: app\.py: exit: C has another meaning for this name$' "$tmp/err" && grep -q '^kept	' "$tmp/out" \
    || { cat "$tmp/out" "$tmp/err"; fail 'a name of an included header'; }
hinted 'class P:
    s: str
def f(p: P) -> P: ...
def kept(p: P) -> int: ...' --print
[ "$status" -eq 0 ] && grep -q '^linkpytypes: app\.py: f: ' "$tmp/err" && grep -q '^kept	' "$tmp/out" \
    || { cat "$tmp/out" "$tmp/err"; fail 'a struct that cannot be a result'; }

# A function whose hints are those that a named type is defined with. The module that
# defines it is read, not run.
mkdir -p "$tmp/path/defs"
cat > "$tmp/path/defs/types.py" <<'END'
raise SystemExit(3)
from collections.abc import AsyncIterator, Awaitable, Callable, Iterable, Set
from typing import TYPE_CHECKING, Any, Protocol, TypeAlias, Union
class Start(Protocol):
    def __call__(self, status: str, /) -> None: ...
class Extra: ...
Env: TypeAlias = dict[str, Any]
App: TypeAlias = Callable[[Env, Start], Iterable[bytes]]
AsyncApp = Callable[[Env], Awaitable[None]]
Maybe = Callable[[Env, "Extra | None"], Iterable[bytes]]
SetApp = Callable[[Env], Set[bytes]]
if TYPE_CHECKING:
    Hidden = dict[str, bytes]
else:
    Hidden = Any
HApp = Callable[[Hidden, Start], Iterable[bytes]]
GenApp = Callable[[Env, bytes], Awaitable[AsyncIterator[bytes]]]
IterApp = Callable[[Env, int], AsyncIterator[bytes]]
UApp = Callable[[Env, Union[None, dict[str, Union[int, str]], list[Union[int, tuple]]]], Iterable[bytes]]
Undeclared = Callable[[Env, Env], Iterable[bytes]]
Loop = Callable[["Loop"], Iterable[bytes]]
Twice = Callable[[Extra], Iterable[bytes]]
Again = Callable[[Extra], Iterable[bytes]]
END
cat > "$lib/defs.types.py.h" <<'END'
#include "lib.types.py.h"
typedef struct out app1(struct in e, int s);
typedef struct out app2(struct in e);
typedef app1 App;
typedef app2 AsyncApp;
typedef app1 Maybe;
typedef app2 Loop;
typedef app2 SetApp;
typedef app1 HApp;
typedef app1 GenApp;
typedef app1 IterApp;
typedef app1 UApp;
typedef app2 Twice;
typedef app2 Again;
END
sed -i '/typedef struct out App/d' "$lib/lib.types.py.h"
from='from defs.types import App, AsyncApp, Env, Extra, Loop, Start
from collections.abc import AsyncIterator, Iterable, Awaitable
import collections.abc
from typing import Any, Literal, Optional, Union, Annotated
import typing, typing as t'
defined() { # case, a def of f, the typedef
    want=$(printf '#include "defs.types.py.h"\nextern %s f;\n' "$3" > "$tmp/app.py.h"; run "$tmp/app.py.h" --print; cat "$tmp/out")
    hinted "$from
$2" --print
    [ -n "$want" ] && [ "$(grep '	' "$tmp/out")" = "$want" ] && [ ! -s "$tmp/err" ] || { cat "$tmp/out" "$tmp/err"; fail "$1"; }
}
other() { # case, a def of f, message
    skipped "$1" "$from
$2" "f: $3"
}
defined 'the hints of a type' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
defined 'in quotes' 'def f(environ: "Env", start: "Start") -> "Iterable[bytes]": ...' app1
defined 'an alias written out' 'def f(environ: dict[str, Any], start: Start) -> Iterable[bytes]: ...' app1
defined 'names of typing' 'def f(environ: typing.Dict[str, t.Any], start: Start) -> t.Iterable[bytes]: ...' app1
defined 'an alias of the module' 'E = Env
def f(environ: E, start: Start) -> Iterable[bytes]: ...' app1
defined 'an annotated hint' 'def f(environ: Annotated[Env, 1], start: Start) -> Iterable[bytes]: ...' app1
defined 'an optional' 'def f(environ: Env, extra: Optional[Extra]) -> Iterable[bytes]: ...' app1
defined 'a union' 'def f(environ: Env, extra: Union[None, Extra] = None) -> Iterable[bytes]: ...' app1
defined 'a coroutine of a type' 'async def f(environ: Env) -> None: ...' app2
defined 'an awaitable' 'def f(environ: Env) -> Awaitable[None]: ...' app2
defined 'a type with itself in it' 'def f(loop: Loop) -> Iterable[bytes]: ...' app2
defined 'a set of collections.abc' 'def f(environ: Env) -> collections.abc.Set[bytes]: ...' app2
defined 'its name in typing' 'def f(environ: Env) -> t.AbstractSet[bytes]: ...' app2
defined 'the branch for type checkers' 'def f(hidden: dict[str, bytes], start: Start) -> Iterable[bytes]: ...' app1
defined 'an asynchronous generator' 'async def f(environ: Env, n: int) -> AsyncIterator[bytes]: yield b""' app1
defined 'one that has a generator in it' 'async def f(environ: Env, b: bytes) -> AsyncIterator[bytes]:
    def g(): yield 1' app1
defined 'text beside a hint' 'def f(environ: Annotated[Env, "the environ"], start: Start) -> Iterable[bytes]: ...' app1
defined 'a union with unions in it' 'def f(e: Env, u: Optional[list[tuple | int] | dict[str, Union[str, int]]]) -> Iterable[bytes]: ...' app1
: > "$lib/collections.abc.py.h"
defined 'a header for collections.abc' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
rm "$lib/collections.abc.py.h"

no="the result: 'Iterable\[bytes\]' has no C type"
other 'no coroutine' 'def f(environ: Env) -> None: ...' "parameter 'environ': .*/defs\.types\.py\.h has no typedef 'Env'"
other 'a parameter fewer' 'def f(environ: Env) -> Iterable[bytes]: ...' "parameter 'environ': .* has no typedef 'Env'"
printf 'typedef struct in Env; typedef int Start; typedef struct in Extra;\n' >> "$lib/defs.types.py.h"
defined 'named parameters too' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
other 'one parameter fewer' 'def f(environ: Env) -> Iterable[bytes]: ...' "$no"
other 'one more' 'def f(environ: Env, start: Start, n: int) -> Iterable[bytes]: ...' "$no"
other 'another item' 'def f(environ: Env, start: Start) -> Iterable[str]: ...' "the result: 'Iterable\[str\]' has no C type"
other 'another container' 'def f(environ: Env, start: Start) -> list[bytes]: ...' "the result: 'list\[bytes\]' has no C type"
other 'an asynchronous one' 'async def f(environ: Env, start: Start) -> Iterable[bytes]: ...' "the result of an 'async def' has no C type"
other 'a class of the same name' 'class Start:
    n: int
def f(environ: Env, start: Start) -> Iterable[bytes]: ...' "$no"
other 'a set for a Set' 'def f(environ: Env) -> t.Set[bytes]: ...' "the result: 't.Set\[bytes\]' has no C type"
other 'the other branch' 'def f(hidden: Any, start: Start) -> Iterable[bytes]: ...' "parameter 'hidden': 'Any' has no C type"
other 'a generator for a coroutine' 'async def f(environ: Env, b: bytes) -> AsyncIterator[bytes]: yield b""' "parameter 'b': 'bytes' has no C type"
other 'another union' 'def f(e: Env, u: Optional[Union[dict[str, Union[int, tuple]], list[Union[int, str]]]]) -> Iterable[bytes]: ...' "parameter 'u': .* has no C type"
other 'a literal' 'def f(environ: Literal["GET /x y"], start: Start) -> Iterable[bytes]: ...' "parameter 'environ': .* has no C type"
other 'a type without a typedef' 'def f(environ: Env, start: Env) -> Iterable[bytes]: ...' "$no"
other 'two types' 'def f(extra: Extra) -> Iterable[bytes]: ...' "has the hints of both 'Twice' and 'Again'"
# The path is Python's, but nothing on it is run, and the module's package is where it starts.
echo "raise SystemExit('ran')" > "$tmp/path/signal.py"
defined 'a module that Python has too' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
rm "$tmp/path/signal.py"
PYTHONSAFEPATH=1 defined 'a safe path' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
tool=$(realpath "$tool")
include=$(realpath "$include")
cd "$tmp"
PYTHONPATH=path defined 'a relative path' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' app1
cd - > /dev/null
mkdir -p "$tmp/top/shop/defs"
touch "$tmp/top/shop/__init__.py"
echo 'Env = int' > "$tmp/top/shop/defs/types.py"
printf '%s\ndef f(environ: Env, start: Start) -> Iterable[bytes]: ...\n' "$from" > "$tmp/top/shop/web.py"
run "$tmp/top/shop/web.py"
[ "$status" -eq 0 ] || { cat "$tmp/err"; fail 'a package with a module of that name'; }
rm -r "$tmp/path/defs"
other 'a module that is not there' 'def f(environ: Env, start: Start) -> Iterable[bytes]: ...' "$no, and there is no source of 'defs.types' on Python's path"
if "${LINKPY_PYTHON:-$4}" -c 'import wsgiref.types' 2> /dev/null; then
    printf '#include "defs.types.py.h"\ntypedef app1 WSGIApplication;\n' > "$lib/wsgiref.types.py.h"
    hinted 'from wsgiref.types import StartResponse, WSGIEnvironment
from collections.abc import Iterable
def f(environ: WSGIEnvironment, start_response: StartResponse) -> Iterable[bytes]:
    return []' --print
    grep -q '^f	' "$tmp/out" || { cat "$tmp/err"; fail 'a WSGI application'; }
else
    echo 'no wsgiref.types in this Python: not checked'
fi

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
printf 'x = 1\0\n' > "$m"
run "$m"
refused 'a null byte' 'app\.py: .*null bytes'
hinted 'def f() -> int: ...'
TMPDIR=/nonexistent hinted 'def f() -> int: ...'
refused 'no work directory' 'cannot create a work directory'
LINKPY_PYTHON=/nonexistent hinted 'def f() -> int: ...'
refused 'no Python' '/nonexistent'
rm "$m"
run "$m"
refused 'no module' 'cannot read '
[ -z "$(ls -A "$tmp/tmp")" ] || fail "left behind: $(ls -A "$tmp/tmp")"
echo ok
