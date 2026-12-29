import sys

def show(x, *more):
    return repr((x, *more) if more else x).encode()

show_text = show_bytes = show_shapes = show_scores = show_odds = show_value = show

show_inner = show

def use_any(a):
    return show(a(20) if callable(a) else a)

def use_methods(m):
    return show(m.moves.up(), m.moves.down(), m.x)

def lent(lender):
    for i in range(3):
        assert [p.x for p in lender(2)] == [1, 3]
    return 1

def show_table(t):
    assert type(t) is dict
    return show(t)

def change_table(t):
    t["new"] = t.pop("a")
    return show(t)

def get_shower():
    return lambda t, p: show(t, p)

def raises(kind, message, function, *args):
    try:
        function(*args)
    except kind as e:
        assert type(e) is kind and message in str(e), repr(e)
        return
    raise AssertionError(f"no {kind.__name__}")

def results(maker, texter, giver, lister, pointer):
    assert maker(1) == "\xe9" and maker(2) == 7
    assert maker(4) == {"a": 1, "b": None}
    assert maker(5) is None
    raises(RuntimeError, "maker() failed", maker, 0)
    raises(RuntimeError, "said so", maker, -1)
    raises(RuntimeError, "9", maker, 9)
    assert texter(0) == "lent" and texter(1) == ""
    assert giver(3) == b"xxx" and giver(0) == b""
    assert lister(2) == [b"x", b"xx"]
    assert [(p.x, p.y) for p in pointer(2)] == [(0, 0), (1, 1)]
    raises(RuntimeError, "NULL", giver, -1)
    raises(RuntimeError, "item 1", lister, -1)
    return 1

def many(giver, lister):
    for i in range(2000):
        giver(65536)
        try:
            lister(-1)
        except RuntimeError:
            pass
    return 1

def blocks():
    return sys.getallocatedblocks()

show_tuples = show_namespaces = show

def swap(s):
    assert type(s) is tuple
    return s[1], s[0]

noted = []

def note(o, same):
    noted.append(o)
    return o is same

def keeps(keeper):
    o = object()
    return keeper(o) is o and noted[-1] is o and keeper(None) is None and noted[-1] is None
