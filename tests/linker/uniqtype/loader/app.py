"""linkpy.load's handling of _linkpy_uq, run beside py_calls_lua_point's
uniqtype-mode library; argv[1] is py_calls_lua_reject_ptr's, which the host
refuses. A _linkpy_uq that is there but does not import is reported as
such; a library that does not load yet is not refused for good; a refusal
raised again is a fresh exception. The test passes on the texts."""
import os
import shutil
import sys
import tempfile
import traceback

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

# A path with no library yet, then one.
later = os.path.join(tmp, "libinit.so")
try:
    linkpy.load("shapes", later)
except OSError as e:
    print("not loaded:", type(e).__name__, flush=True)
os.symlink(os.path.abspath("libinit.so"), later)
m = linkpy.load("shapes", later)
print("then", m.describe(m.make_point(3, 4)), flush=True)
shutil.rmtree(tmp)

# A refusal, three times: the same text, a new exception each time, whose
# traceback does not grow.
raised = []
for _ in range(3):
    try:
        linkpy.load("shapes", sys.argv[1])
    except ImportError as e:
        raised.append(e)
if len(raised) != 3 or len({str(e) for e in raised}) != 1:
    raise SystemExit(f"refused differently: {raised}")
if raised[1] is raised[2]:
    raise SystemExit("the same exception raised again")
depths = [len(traceback.extract_tb(e.__traceback__)) for e in raised[1:]]
if depths[0] != depths[1]:
    raise SystemExit(f"the traceback grew: {depths}")
print("refused again, afresh")
