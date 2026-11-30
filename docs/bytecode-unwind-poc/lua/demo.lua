local native = require("unwtest")

local function luafoo(n)
  if n > 0 then
    local r = luafoo(n - 1)   -- not a tail call: the frame stays
    return r
  end
  native()
  return 0
end

function luabar(x)
  local r = luafoo(x)
  return r
end

local K = {}
function K:init()
  -- pcall is a C function: it re-enters the interpreter, so the CallInfo
  -- of a C function sits in the middle of the chain here.
  local ok = pcall(luabar, 2)
  return ok
end

local function main()
  local ok = K:init()
  return ok
end

main()
