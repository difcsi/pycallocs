"""A Python host refusing a uniqtype-mode Lua stub library for a by-reference
parameter (py_calls_lua_reject_ptr's): the load raises, the library's
symbols stay out of the global scope, and a call from C into it then fails
rather than reach Lua by reference. The test passes on the texts."""
import ctypes
import os
import signal

import linkpy

try:
    m = linkpy.load("shapes")
except ImportError as e:
    print("ImportError:", e, flush=True)
else:
    raise SystemExit("unexpectedly loaded a pointer-taking cross-language module")
if hasattr(ctypes.CDLL(None), "linkpy_uq_callee_lang"):
    raise SystemExit("the refused library's symbols are global")
print("not global", flush=True)
# A call from C, in a child: the callee runtime's handler fails it, naming
# the function and the host's reason.
pid = os.fork()
if pid == 0:
    point = (ctypes.c_int * 2)(1, 2)
    ctypes.CDLL("./libinit.so").bump(point)
    os._exit(0)
_, status = os.waitpid(pid, 0)
if not os.WIFSIGNALED(status) or os.WTERMSIG(status) != signal.SIGABRT:
    raise SystemExit(f"a call into the refused library ended with status {status:#x}")
print("call refused")
