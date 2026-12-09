"""A Python host loading a uniqtype-mode stub library without the liballocs
preload: linkpy.load raises the refusal, and the interpreter goes on. The
test passes on the texts."""
import sys

import linkpy

try:
    linkpy.load(sys.argv[1])
except ImportError as e:
    print("refused:", e, flush=True)
else:
    raise SystemExit("loaded without the liballocs preload")
print("still running")
