-- linkpy.load's handling of linkpy_uq, run beside lua_calls_py_point's
-- uniqtype-mode library: a library that does not load yet is not refused
-- for good. The test passes on the texts.
local linkpy = require("linkpy")
local dir = io.popen("pwd"):read("l") .. "/loader_later"
os.execute(string.format("rm -rf %q && mkdir %q", dir, dir))
local later = dir .. "/libinit.so"
local ok, err = pcall(linkpy.load, "shapes", later)
assert(not ok, "loaded a library that is not there")
print("not loaded: " .. tostring(err))
assert(os.execute(string.format("ln -s ../libinit.so %q", later)))
local m = linkpy.load("shapes", later)
print("then " .. m.describe(m.make_point(3, 4)))
os.execute(string.format("rm -r %q", dir))
