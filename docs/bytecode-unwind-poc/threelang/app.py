"""The Python part of the three-language trace: a Python host calling a Lua
function through its linkpy binding, from nested Python functions."""
import sys

import linkpy

m = linkpy.load("mytest")


def halve(x):
    return m.divide(x, 2)


def main():
    return halve(6)


r = main()
print("python got", r)
sys.exit(0 if abs(r - 3.0) < 1e-6 else 1)
