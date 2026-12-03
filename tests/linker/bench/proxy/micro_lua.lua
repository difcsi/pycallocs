-- Lua-side micro-benchmarks for the by-reference route.
-- usage: lua micro_lua.lua OP[,OP...] N [REPS]   (LUA_CPATH must reach
-- luaproxy.so and <build>/bench/proxy/{pcount,ptrprobe}.so; cwd = the route's
-- work dir for ./points.so; run by proxy_bench.py). On the contrib/lua fork, the built-in `allocs` stands
-- in for luaproxy, as in tests/linker/cross/bench_lua_py_ref/src/app.lua.
local is_native, native = pcall(require, "allocs")
if is_native then package.loaded.luaproxy = native end
local allocs = require("luaproxy")
local pc = require("pcount")
local probe = require("ptrprobe")
local p = allocs.load("./points.so").new_point(3, 4)
assert(p.x == 3 and p.y == 4)
local address_of = allocs.address_of
local ops = {
  empty = function(n) for _ = 1, n do end end,
  call_type = function(n) local t = type for _ = 1, n do t(p) end end,
  require = function(n) local r = require for _ = 1, n do r("luaproxy") end end,
  pcall_require = function(n) local r = require for _ = 1, n do pcall(r, "luaproxy") end end,
  address_of = function(n) local f = address_of for _ = 1, n do f(p) end end,
  pcall_address_of = function(n) local f = address_of for _ = 1, n do pcall(f, p) end end,
  c_noop = function(n) local f = probe.noop for _ = 1, n do f(p) end end,
  c_full = function(n) local f = probe.full for _ = 1, n do f(p) end end,
  c_require_only = function(n) local f = probe.require_only for _ = 1, n do f(p) end end,
  c_getfield_only = function(n) local f = probe.getfield_only for _ = 1, n do f(p) end end,
  c_addr_cached = function(n) local f = probe.addr_cached for _ = 1, n do f(p) end end,
  c_addr_direct = function(n) local f = probe.addr_direct for _ = 1, n do f(p) end end,
  getx = function(n) for _ = 1, n do local _ = p.x end end,
}
local function counts(f, n)
  local q0 = probe.queries()
  local t0 = os.clock(); local i0, c0 = pc.read()
  f(n)
  local i1, c1 = pc.read(); local t1 = os.clock()
  return i1 - i0, c1 - c0, (t1 - t0) * 1e9, probe.queries() - q0
end
local function median(t) table.sort(t) return t[(#t + 1) // 2] end
local n = tonumber(arg[2]); local reps = tonumber(arg[3] or "5"); local n1 = n // 10
for op in arg[1]:gmatch("[^,]+") do
  local f = assert(ops[op], "unknown op " .. op)
  f(1000)
  local cols = {{}, {}, {}, {}}
  for _ = 1, reps do
    local a = {counts(f, n1)}; local b = {counts(f, n)}
    for j = 1, 4 do table.insert(cols[j], (b[j] - a[j]) / (n - n1)) end
  end
  local mins = {}
  for j = 1, 4 do local c = {table.unpack(cols[j])} table.sort(c) mins[j] = c[1] end
  print(string.format("micro %s: %.1f ns/iter (min %.1f) instr %.0f cycles %.0f (min %.0f) queries %.2f n=%d reps=%d",
    op, median(cols[3]), mins[3], median(cols[1]), median(cols[2]), mins[2], median(cols[4]), n, reps))
  io.stdout:flush()
end
