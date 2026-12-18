"""A Python host loading a uniqtype-mode Python stub library: _linkpy_uq
refuses it, as the auditor refuses a same-language linkstub, before its
symbols are made global. A call from C into its stubs then fails rather
than start a second CPython. The test passes on the texts."""
import ctypes
import os
import signal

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
# A call from C, in a child: the callee runtime's handler aborts, naming the
# function and the host's refusal (linkpy_uq_refuse), before starting a VM.
pid = os.fork()
if pid == 0:
    ctypes.CDLL("./libinit.so").twice(2)
    os._exit(0)
_, status = os.waitpid(pid, 0)
if not os.WIFSIGNALED(status) or os.WTERMSIG(status) != signal.SIGABRT:
    raise SystemExit(f"a call into the refused library ended with status {status:#x}")
print("call refused")
