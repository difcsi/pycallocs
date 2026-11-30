local native = require("unwtest")
local what = arg[1]

if what == "coroutine" then
  local function body()
    native()                       -- inside a coroutine
    coroutine.yield(1)
    native()                       -- after being resumed again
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
    native()
    return 0
  end
  rec(tonumber(arg[2]))

elseif what == "anon" then
  local t = { 3, 1, 2 }
  table.sort(t, function (a, b) native(); return a < b end)   -- anonymous, called from C

elseif what == "dump" then
  local function original() native() end
  local stripped = load(string.dump(original, true))          -- no debug information
  local kept = load(string.dump(original))
  -- upvalue 'native' is lost by dump; give it back through the global table
  _G.native = native
  local src = "local function inner() native() end inner()"
  load(string.dump(load(src, "=precompiled")))()

elseif what == "reuse" then
  local function run(name)
    local f = load("local native = ...\nlocal function " .. name .. "() native() end\n" .. name .. "()", "=" .. name)
    f(native)
  end
  run("first_");  collectgarbage()
  run("second");  collectgarbage()
  run("third_");  collectgarbage()
end
