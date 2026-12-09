-- Lua HOST, Python callee that raises ValueError: the call raises a Lua
-- error, and a good call after it returns its value.
local linkpy = require("linkpy")
local m = linkpy.load("raiser")
local ok, err = pcall(m.halve, 7)
assert(not ok, "halve(7) did not raise")
print("caught: " .. tostring(err))
local r = m.halve(42)
assert(r == 21, "halve(42) returned " .. tostring(r))
print("ok")
os.exit(0)
