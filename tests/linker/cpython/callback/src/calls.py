import sys
import threading
import traceback
from collections import namedtuple
from types import SimpleNamespace

# The C functions of the run going on; starts keeps those of all runs.
every = more = tree = lookup = results = texts = start = None
starts = []

def seen():
    return texts(0)

def raises(kind, function, *args, says="", **kwargs):
    """`function` raises exactly `kind`, saying `says`, and its C function is not called."""
    before = seen()
    try:
        function(*args, **kwargs)
    except BaseException as e:
        assert type(e) is kind, repr(e)
        text = "\n".join([str(e), *getattr(e, "__notes__", [])])
        # Python's own errors have no notes before 3.12.
        assert says in text or kind is not TypeError and sys.version_info < (3, 12), text
    else:
        raise AssertionError(f"no {kind.__name__}")
    assert seen() == before, "C was called"

GOOD = dict(i=-7, small=255, d=1.5, b=True, s="é", bytes=b"a\0b", latin="é", headers=[("n", "v")], p=(1, 2.0))

def call(*last, **changed):
    return every(*{**GOOD, **changed}.values(), *last)

def saw(text):
    got = seen().split(" ", 2)[2]
    assert text in got, got

class Text(str):
    pass

class Whole(int):
    pass

Header = namedtuple("Header", "name value")

def all_arguments():
    assert call() == 7
    saw("i=-7 small=255 d=1.5 b=1 s=c3a9 bytes=610062 latin=e9 headers=1 name=6e value=76 p=1,2 last=0")

def last_argument():
    call(None)
    saw("last=0")
    call(ValueError)
    saw("last=1")

def other_kinds():
    call(s=None, d=3, b=False, latin=b"\xff\0", i=Whole(4))
    saw("i=4 small=255 d=3 b=0 bytes=610062 latin=ff00")
    call(s="", bytes=b"", latin="")
    saw("b=1 s= bytes= latin= headers")
    call(p=SimpleNamespace(x=5, y=6.5))
    saw("p=5,6.5")

def header_lists():
    call(headers=(("a", b"b"), ("c", "d")))
    saw("headers=2 name=61 value=62 name=63 value=64 p")
    call(headers=[])
    saw("headers=0 p")
    call(headers=[Header(Text("a"), Text("b"))])
    saw("headers=1 name=61 value=62 p")

def argument_counts():
    raises(TypeError, every, 1, says="every() takes from 9 to 10 arguments (1 given)")
    raises(TypeError, call, 1, 2, says="every() takes from 9 to 10 arguments (11 given)")
    raises(TypeError, more, says="more() takes 3 arguments (0 given)")
    raises(TypeError, start, "200", headers=[])

def wrong_types():
    raises(TypeError, call, i="5", says="argument 1: expected int, not str")
    raises(TypeError, call, i=True, says="argument 1: expected int, not bool")
    raises(TypeError, call, d="1", says="argument 3: expected float, not str")
    raises(TypeError, call, b=1, says="argument 4: expected bool, not int")
    raises(TypeError, call, s=b"x", says="argument 5: expected str or None, not bytes")
    raises(TypeError, call, bytes="x", says="argument 6: expected bytes, not str")
    raises(TypeError, call, bytes=bytearray(b"x"), says="argument 6: expected bytes, not bytearray")
    raises(TypeError, call, latin=None, says="argument 7: expected str or bytes, not NoneType")
    raises(TypeError, call, p=5, says="argument 9: expected a tuple of 2 items or an object with attribute 'x', not int")

def wrong_headers():
    raises(TypeError, call, headers=[("Content-Length", 5)],
           says="argument 8, item 0, member 'value': expected str or bytes, not int")
    raises(TypeError, call, headers=[("a", "b"), ("a", "b", "c")],
           says="argument 8, item 1: expected a tuple of 2 items or an object with attribute 'name', not a tuple of 3")
    raises(TypeError, call, headers=(h for h in [("a", "b")]), says="argument 8: expected a list or tuple, not generator")
    raises(TypeError, call, headers={"a": "b"}, says="argument 8: expected a list or tuple, not dict")

def does_not_fit():
    raises(OverflowError, call, i=2**40, says="argument 1")
    raises(OverflowError, call, i=2**80, says="argument 1")
    raises(OverflowError, call, small=256, says="argument 2")
    raises(OverflowError, call, small=-1, says="argument 2")
    raises(OverflowError, call, d=10**400, says="argument 3")
    raises(OverflowError, more, 0, 1e300, b"", says="argument 2")
    raises(OverflowError, more, 0, 0.5, bytes(256), says="argument 3")
    raises(UnicodeEncodeError, call, headers=[("a", "€")], says="argument 8, item 0, member 'value'")
    raises(UnicodeEncodeError, call, s="\ud800", says="argument 5")
    raises(ValueError, call, s="a\0b", says="argument 5")

def raising_attribute():
    class Odd:
        x = 1
        @property
        def y(self):
            raise KeyError("odd")
    raises(KeyError, call, p=Odd(), says="argument 9, member 'y'")

def changed_while_converted():
    class Clears:
        value = "v"
        @property
        def name(self):
            headers.clear()
            return "".join(["na", "me"])
    headers = [Clears(), ("a", "b")]
    call(headers=headers)
    saw("headers=2 name=6e616d65 value=76 name=61 value=62 p")

def enums_and_floats():
    assert more(0, 0.5, b"abc") == 1
    saw("c=0 f=0.5 len=3")
    assert more(1, float("inf"), bytes(255)) == 0
    saw("c=1 f=inf len=255")

def nested_arrays():
    assert tree((1, [(2, []), (3, ((4, ()),))])) == 10
    inside = []
    inside.append((1, inside))
    raises(RecursionError, tree, (1, inside))

def not_buffers():
    r = lookup(("red", 1), ("yes", True))
    saw("option=red,1 choice=yes,1")
    assert (r.name, r.id, r.color, r.n) == (b"abcde\0", bytes([1, 2, 3, 4, 5, 6, 7, 255]), 1, 7)
    raises(TypeError, lookup, b"red", ("yes", True), says="argument 1: expected a tuple of 2 items")
    raises(TypeError, lookup, ("red", 1), b"yes", says="argument 2: expected a tuple of 2 items")

def result_values():
    p = results(3)
    assert (p.x, p.y) == (3, 0.5)
    assert texts(1) is None
    try:
        texts(2)
    except UnicodeDecodeError:
        return
    raise AssertionError("no UnicodeDecodeError")

def returned_callable():
    self = seen_self(start)
    write = start("200 OK", [], None)
    saw("status=323030204f4b headers=0 exc_info=0")
    assert write(b"xy") is None
    assert seen().split(" ")[1] == f"write({self})"
    saw("data=7879")
    raises(TypeError, write, "xy", says="wsgi_write() argument 1: expected bytes, not str")
    assert start("", []) is None

def seen_self(function):
    function("x", [])
    return seen().split("(")[1].split(")")[0]

def own_self():
    assert [seen_self(s) for s in starts[-2:]] in (["one", "two"], ["two", "one"])

def raised_in_c():
    for which, message in (-1, "refused"), (101, "second"):
        try:
            results(which)
        except RuntimeError as e:
            assert type(e) is RuntimeError and str(e) == message, repr(e)
        else:
            raise AssertionError("no RuntimeError")
        assert results(1).x == 1

def raised_nested():
    assert results(100).x == 1

def references():
    kept = [("name", "value")], b"bytes", "latin", (1, 2.0), object()
    before = [sys.getrefcount(k) for k in kept]
    for i in range(1000):
        call(kept[4], headers=kept[0], bytes=kept[1], latin=kept[2], p=kept[3])
        try:
            call(kept[4], headers=kept[0], bytes=kept[1], latin=kept[2], p=(1, kept[3]))
        except TypeError:
            pass
    assert [sys.getrefcount(k) for k in kept] == before

def itself_inside():
    assert callable(start) and start.__name__ == "wsgi_start_response"

CHECKS = [all_arguments, last_argument, other_kinds, header_lists, argument_counts, wrong_types, wrong_headers,
          does_not_fit, raising_attribute, changed_while_converted, enums_and_floats, nested_arrays, not_buffers, result_values,
          returned_callable, own_self, raised_in_c, raised_nested, references, itself_inside]

def held(check):
    try:
        check()
        return 1
    except BaseException:
        print(f"{check.__name__}:", file=sys.stderr)
        traceback.print_exc()
        return 0

def run(which, *functions):
    global every, more, tree, lookup, results, texts, start
    if which == len(CHECKS):
        return -1
    every, more, tree, lookup, results, texts, start = functions
    starts.append(start)
    return held(CHECKS[which])

def catches_refusal():
    try:
        results(-1)
    except RuntimeError as e:
        assert str(e) == "refused"
        return
    raise AssertionError("no RuntimeError")

def on_a_thread():
    done = []
    thread = threading.Thread(target=lambda: done.append(held(all_arguments)))
    thread.start()
    thread.join()
    assert done == [1]

def later(which):
    return held([all_arguments, on_a_thread, catches_refusal][which])
