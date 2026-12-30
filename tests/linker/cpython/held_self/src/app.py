import threading
import time

have = []


def keep(ask, add, both, which):
    have[:] = [f for i, f in enumerate((ask, add, both)) if which >> i & 1]
    return len(have)


def kept():
    """5 from each: what C had put there before it called free()."""
    total = 0
    for f in have:
        if hasattr(f, "ask"):
            assert f.add(1) == 6 and f.add(-1) == 5
            total += f.ask()
        else:
            total += f(0) if f.__name__ == "add" else f()
    return total


def drop(in_thread):
    if in_thread:
        t = threading.Thread(target=have.clear)
        t.start()
        t.join()
    have.clear()
    return 0


def drops(ask):
    return ask()


def same(a, b):
    return int(a == b and hash(a) == hash(b))


more = []


def keep_more(ask, named):
    more.append((ask, named.add))
    return len(more)


def ask_all():
    # With time for Alaska, which moves memory every 50 ms.
    for _ in range(3):
        time.sleep(0.1)
        for i, (ask, add) in enumerate(more):
            assert (ask(), add(1), add(-1)) == (2 * i, 2 * i + 1, 2 * i), i
    n = len(more)
    more.clear()
    return n
