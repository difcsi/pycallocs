-- Edge cases of the Lua host's by-reference argument handling.
--
-- (a) package.loaded.luaproxy is dropped after the proxy exists: the first
--     call must still find luaproxy (through require) and hand the address on.
-- (b) a plain table is not a proxy: the call fails with the by-reference
--     message rather than crashing.
local linkpy = require("linkpy")
local allocs = require("luaproxy")
local pts = allocs.load("./points.so")
local p = pts.new_point(3, 4)
local shapes = linkpy.load("shapes")

package.loaded.luaproxy = nil
shapes.bump(p)
assert(p.x == 103 and p.y == 4, "bump through a re-required luaproxy not visible")

local ok, err = pcall(shapes.bump, {x = 1, y = 2})
assert(not ok, "a plain table must be rejected")
assert(tostring(err):find("by-reference arguments must be luaproxy proxies", 1, true),
       "unexpected error: " .. tostring(err))
print("byref edges ok")
os.exit(0)
