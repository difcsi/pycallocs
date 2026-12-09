"""linkpy.load's handling of _linkpy_uq, run beside py_calls_lua_point's
uniqtype-mode library: a _linkpy_uq that is there but does not import is
reported as such. The test passes on the texts."""
import os
import shutil
import sys
import tempfile

import linkpy

tmp = tempfile.mkdtemp()

# A broken _linkpy_uq ahead of the real one on sys.path.
with open(os.path.join(tmp, "_linkpy_uq.py"), "w") as f:
    f.write('raise ImportError("a bad build")\n')
sys.path.insert(0, tmp)
try:
    linkpy.load("shapes")
except ImportError as e:
    print("broken:", e, flush=True)
else:
    raise SystemExit("loaded through a broken _linkpy_uq")
sys.path.remove(tmp)
shutil.rmtree(tmp)
print("ok")
