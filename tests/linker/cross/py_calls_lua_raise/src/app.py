"""Python HOST, Lua callee that calls error("boom"): the call raises
RuntimeError in Python, and a good call after it returns its value."""
import sys

import linkpy

m = linkpy.load("raiser")
try:
    m.halve(7)
except RuntimeError as e:
    print("caught:", e)
else:
    sys.exit("halve(7) did not raise")
r = m.halve(42)
if r != 21:
    sys.exit(f"halve(42) returned {r}")
print("ok")
