import sys

closes = {}

def count_close(which):
    closes[which] = closes.get(which, 0) + 1

def generator(which, *items, last=None):
    try:
        yield from items
        if last is not None:
            raise last
    finally:
        count_close(which)

class Response:
    def __iter__(self):
        return iter([b"one", b"two"])
    def __call__(self):
        raise AssertionError("called, not iterated")
    def close(self):
        count_close(2)

class Late:
    def __init__(self):
        self.steps = iter([b"a", None, b"late"])
    def __iter__(self):
        return self
    def __next__(self):
        item = next(self.steps)
        if item is None:
            raise StopIteration
        return item

class BadClose(list):
    def close(self):
        raise RuntimeError("close failed")

class Unusable:
    def __init__(self, which):
        self.which = which
    def close(self):
        count_close(self.which)

class NoIterator(Unusable):
    def __iter__(self):
        raise ValueError("not today")

KEPT = [b"a"]

STREAMS = {
    0: lambda: [b"a", b"", b"bc"],
    1: lambda: generator(1, b"x", b"y"),
    2: Response,
    3: lambda: generator(3, last=ValueError("at once")),
    4: lambda: generator(4, b"x", last=ValueError("midway")),
    5: lambda: generator(5, b"x", last=SystemExit(3)),
    6: lambda: ["str", b"b"],
    7: lambda: [b"a", None, b"b"],
    8: Late,
    9: lambda: b"plain",
    10: lambda: [bytes(1 << 20)],
    11: lambda: BadClose([b"a"]),
    12: lambda: KEPT,
    13: lambda: NoIterator(13),
    14: lambda: Unusable(14),
}

def open_stream(which):
    return STREAMS[which]()

def get_op(which):
    return [lambda a, b: a - b, [1]][which]

def get_half(which):
    return lambda a, b: a / b

def get_painter(which):
    return lambda c, unused: {-1: 5, 5: -1}[c]

def closed(which):
    return closes.get(which, 0)

def refs():
    return sys.getrefcount(KEPT)
