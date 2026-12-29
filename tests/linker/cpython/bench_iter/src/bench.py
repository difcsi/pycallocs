from types import SimpleNamespace

BODIES = {n: b"X" * n for n in (0, 65536)}

def body(size):
    data = BODIES[size]
    while True:
        yield data

iterators = {n: body(n) for n in BODIES}

def open_stream(size):
    return body(size)

def next_fixed(size):
    data = next(iterators[size])
    return SimpleNamespace(data=data, len=len(data))
