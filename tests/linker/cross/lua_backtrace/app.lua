-- Lua HOST calling a Python function through linkpy from nested Lua
-- functions. Run under a debugger by check_lua_backtrace.sh: with a Lua that
-- provides the native-call transition, a debugger stopped in the callee sees
-- inner(), outer() and the main chunk as its callers.
local linkpy = require("linkpy")
local m = linkpy.load("mytest")

local function inner()
  local r = m.divide(6, 3)
  return r
end

local function outer()
  local r = inner()
  return r
end

local r = outer()
print("lua got", r)
assert(math.abs(r - 2.0) < 1e-6, "divide(6,3) ~= 2.0")
os.exit(0)
