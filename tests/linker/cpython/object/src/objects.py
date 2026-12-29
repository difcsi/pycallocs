import sys
import threading
import traceback

input = counters = maker = words = None

def raises(kind, message, function, *args):
    try:
        function(*args)
    except Exception as e:
        assert type(e) is kind and message in str(e), repr(e)
        return
    raise AssertionError(f"no {kind.__name__}")

def reads():
    assert input.read(3) == b"one"
    assert input.read(0) == b""
    assert input.readline() == b"\n"
    assert input.readline(2) == b"tw"
    assert input.read(-1) == b"o\nthree"
    assert input.read() == b""

def reads_lines():
    assert input.readlines() == [b"one\n", b"two\n", b"three"]
    assert input.readlines(None) == []

def iterates():
    assert iter(input) is input
    assert next(input) == b"one\n"
    assert [line for line in input] == [b"two\n", b"three"]
    raises(StopIteration, "", next, input)

def iterates_over_none():
    assert list(words) == ["a", None, "b"]
    words.rewind()
    assert next(words) == "a"

def is_an_object():
    kind = type(input)
    assert kind.__name__ == "wsgi_input" and callable(input.read)
    assert not hasattr(input, "next") and hasattr(counters["a"], "next")
    assert not hasattr(type(counters["a"]), "__next__") and not hasattr(input, "self")
    raises(TypeError, "wsgi_input", kind)
    try:
        input.x = 1
    except AttributeError:
        return
    raise AssertionError("an attribute was set")

def wrong_arguments():
    raises(TypeError, "wsgi_input.read() argument 1: expected int, not NoneType", input.read, None)
    raises(TypeError, "wsgi_input.read() argument 1: expected int, not str", input.read, "1")
    raises(OverflowError, "", input.read, 2**70)
    raises(TypeError, "wsgi_input.read() takes from 0 to 1 arguments (2 given)", input.read, 1, 2)

def raised_in_c():
    raises(RuntimeError, "no such size", input.read, -2)
    assert next(input) == b"one\n"
    input.readline(-3)
    raises(RuntimeError, "broken", lambda: [line for line in input])
    raises(RuntimeError, "wsgi_input.next() failed", next, input)

def own_self():
    a, b = counters["a"], counters["b"]
    assert type(a) is type(b)
    assert (a.next(1), a.next(1), b.next(5), a.next(1)) == (1, 2, 5, 3)
    assert a.next(1, True) == 5 and a.next(1, False, 10) == 15 and a.next(1, True, 0.5) == 16
    a.reset()
    assert (a.next(1), b.next(1)) == (1, 6)
    b.reset()
    a.reset()

def made_by_c():
    assert maker().next(2) == 2 and maker().next(2) == 4

def references():
    kind = type(maker())
    before = sys.getrefcount(kind)
    for i in range(1000):
        maker()
    assert sys.getrefcount(kind) == before

CHECKS = [reads, reads_lines, iterates, iterates_over_none, is_an_object, wrong_arguments, raised_in_c, own_self, made_by_c, references]

def held(check):
    try:
        check()
        return 1
    except BaseException:
        print(f"{check.__name__}:", file=sys.stderr)
        traceback.print_exc()
        return 0

def run(which, *objects):
    global input, counters, maker, words
    if which == len(CHECKS):
        return -1
    input, counters, maker, words = objects
    return held(CHECKS[which])

def later():
    done = [held(own_self)]
    thread = threading.Thread(target=lambda: done.append(held(made_by_c)))
    thread.start()
    thread.join()
    return int(done == [1, 1])
