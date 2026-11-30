"""Deep recursion, plus a function compiled just before the call.
Usage: deep.py VARIANT [DEPTH]"""
import sys
import pyshim

native = getattr(pyshim, sys.argv[1] if len(sys.argv) > 1 else 'call_native_cpython')
depth = int(sys.argv[2]) if len(sys.argv) > 2 else 100
sys.setrecursionlimit(max(sys.getrecursionlimit(), depth + 100))


def rec(n):
    if n:
        return rec(n - 1)
    return native()


exec("def late():\n    return rec(depth)\n")
late()
