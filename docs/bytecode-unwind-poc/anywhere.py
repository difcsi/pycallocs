"""Native code reached from Python with no transition of ours in the way.
For pyframes.sh: the interpreter loop itself leads a debugger to these frames.

    anywhere.py builtin | ext | ctypes | sleep | nested | thread | deep N
"""
import ctypes
import os
import sys
import threading
import time
import zlib

libc = ctypes.CDLL(None)


def inner(what):
    if what == "builtin":
        return os.getpid()                    # a C function of the interpreter itself
    if what == "ext":
        return zlib.crc32(b"x" * 100)         # an extension module
    if what == "ctypes":
        return libc.usleep(0)                 # through libffi
    if what == "sleep":
        return time.sleep(0.01)               # blocks with the GIL released


def outer(what):
    return inner(what)


def leaf():
    return os.getpid()


def gen():
    yield leaf()


def via_map(x):
    return next(gen())


class K:
    def __init__(self):
        list(map(via_map, [1]))               # a nested interpreter loop


def rec(n):
    if n:
        return rec(n - 1)
    return leaf()


what = sys.argv[1] if len(sys.argv) > 1 else "builtin"
if what == "nested":
    K()
elif what == "thread":
    t = threading.Thread(target=lambda: K())
    t.start()
    t.join()
elif what == "deep":
    depth = int(sys.argv[2])
    sys.setrecursionlimit(depth + 1000)
    rec(depth)
else:
    outer(what)
