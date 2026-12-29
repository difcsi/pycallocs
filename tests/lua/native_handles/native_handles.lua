-- What Lua keeps of an Alaska object follows it when it moves: a view of a
-- field, a slice, and the argument of a closure.
local path = os.getenv("PYCALLOCS_TEST_LIBS") .. "/relocate/relocate.so"

local f = io.open(path)
if not f then
    print("skipped: the fixture is built with Alaska only")
    return
end
f:close()
local m = allocs.load(path)

local l = m.make_line(1, 2, 3, 4)
local a, b = l.a, l.b
local kept
m.call_with(l, allocs.void.fun(m.line.ptr)(function(p) kept = p end))
print(kept == l)
m.relocate_line(l)
l.a.x, l.b.y = 10, 40
print(a.x, b.y, kept.a.x)
a.y = 20
print(l.a.y, l.a == a, m.sum_point(a))

local ints = m.make_ints(5)
for i = 1, 5 do ints[i] = i end
local slice = ints:sub(2, 4)
m.resize_ints(ints, 100)
ints[3] = 33
print(#slice, slice[1], slice[2], slice[3])

l, kept, ints = nil, nil, nil
for _ = 1, 5 do collectgarbage() end
print(a.x, b.y, slice[2])
