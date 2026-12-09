"""A Python host loading a uniqtype-mode Python stub library: _linkpy_uq
refuses it, as the auditor refuses a same-language linkstub, before its
symbols are made global. The test passes on the texts."""
import ctypes

import linkpy

try:
    m = linkpy.load("mytest")
except ImportError as e:
    print("ImportError:", e, flush=True)
else:
    raise SystemExit(f"unexpectedly loaded a Python callee into a Python host: twice(2) = {m.twice(2)}")
# Its runtime's C ABI did not reach the global scope.
if hasattr(ctypes.CDLL(None), "linkpy_uq_callee_lang"):
    raise SystemExit("the refused library's symbols are global")
print("not global", flush=True)
