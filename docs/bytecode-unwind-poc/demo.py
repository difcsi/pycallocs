import sys
import pyshim


def pyfoo(n):
    if n:
        return pyfoo(n - 1)
    return getattr(pyshim, sys.argv[1] if len(sys.argv) > 1 else 'call_native_cpython')()


def gen():
    yield pyfoo(2)


def pybar(x):
    return next(gen())


class K:
    def __init__(self):
        # map() is a C builtin: it re-enters the interpreter, so an entry
        # frame sits in the middle of the chain here.
        list(map(pybar, [1]))


def main():
    K()


main()
