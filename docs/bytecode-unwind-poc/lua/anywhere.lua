-- Native code reached from Lua with no transition of ours in the way.
-- For luaframes.sh: the interpreter loop itself leads a debugger to these
-- frames.
--   anywhere.lua builtin | pcall | sort | coroutine | deep N

local what = arg[1] or "builtin"

local function inner()
  local t = os.time()            -- a C function of the standard library
  return t
end

local function outer()
  local t = inner()
  return t
end

if what == "builtin" then
  outer()

elseif what == "pcall" then      -- a C function re-enters the interpreter
  local ok = pcall(outer)
  assert(ok)

elseif what == "sort" then       -- so does table.sort, for its comparator
  local t = { 3, 1, 2 }
  table.sort(t, function (a, b) os.time(); return a < b end)

elseif what == "coroutine" then
  local function body()
    os.time()
    coroutine.yield(1)
    os.time()                    -- after being resumed again
  end
  local function driver()
    local co = coroutine.create(body)
    coroutine.resume(co)
    coroutine.resume(co)
  end
  driver()

elseif what == "deep" then
  local function rec(n)
    if n > 0 then local r = rec(n - 1); return r end
    return os.time()
  end
  rec(tonumber(arg[2]))
end
