"""A Python host whose arguments do not convert, into a uniqtype-mode Lua
library (py_calls_lua_point's): each call raises TypeError without reaching
Lua, and the module takes the next call. The test passes on the texts."""
import types

import linkpy

m = linkpy.load("shapes")
calls = (
    lambda: m.make_point("three", 4),
    lambda: m.describe(types.SimpleNamespace(x="three", y=4)),
    lambda: m.make_point(1),
)
for call in calls:
    try:
        call()
    except TypeError as e:
        print("refused:", e, flush=True)
    else:
        raise SystemExit("converted an argument that does not fit")
print("then", m.describe(m.make_point(3, 4)))
