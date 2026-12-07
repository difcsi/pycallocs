-- describe loop of the bench apps, with user instructions/cycles read around the
-- timed loop in-process (pcount.so), so start-up does not enter the number.
-- APPMODE=value: {x=3,y=4} table (by value); APPMODE=ref: points.so object.
-- LUA_CPATH must reach <build>/bench/proxy/?.so (pcount, ptrprobe).
local pc = require("pcount")
local has_probe, probe = pcall(require, "ptrprobe")   -- liballocs query counter
local mode = os.getenv("APPMODE")
local arg_obj, shapes
if mode == "ref" then
  local is_native, native = pcall(require, "allocs")
  if is_native then package.loaded.luaproxy = native end
  local allocs = require("luaproxy")
  arg_obj = allocs.load("./points.so").new_point(3, 4)
  print("info view=" .. (is_native and "native" or "proxy"))
else
  arg_obj = {x = 3, y = 4}
end
shapes = require("linkpy").load("shapes")
local f = shapes.describe
for _ = 1, 1000 do assert(f(arg_obj) == 7) end
local n = tonumber(os.getenv("LINKPY_BENCH_CALLS") or "200000")
local function run(k) local q0 = has_probe and probe.queries() or -1
  local i0, c0 = pc.read(); local t0 = os.clock()
  for _ = 1, k do f(arg_obj) end
  local i1, c1 = pc.read(); local t1 = os.clock()
  return i1 - i0, c1 - c0, t1 - t0, (has_probe and probe.queries() or -1) - q0 end
for rep = 1, tonumber(os.getenv("LINKPY_BENCH_REPS") or "5") do
  local ia, ca, ta, qa = run(n // 10); local ib, cb, tb, qb = run(n)
  local d = n - n // 10
  print(string.format("counted describe: instr %.0f cycles %.0f us %.3f queries %.2f", (ib - ia) / d, (cb - ca) / d, (tb - ta) * 1e6 / d, (qb - qa) / d))
end
os.exit(0)
