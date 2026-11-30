"""Python HOST calling a Lua function through linkpy from nested Python
functions. Run under a debugger by check_py_backtrace.sh: with a Python that
provides the native-call transition, a debugger stopped in the callee sees
inner(), outer() and the module as its callers."""
import sys

import linkpy

m = linkpy.load("mytest")


def inner():
    return m.divide(6, 3)


def outer():
    return inner()


r = outer()
print("python got", r)
sys.exit(0 if abs(r - 2.0) < 1e-6 else 1)
