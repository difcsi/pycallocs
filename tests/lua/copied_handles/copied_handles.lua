-- What refers to an Alaska object is counted, and the count goes with it:
-- copied structs, release(), and slots of C objects that move.
local allocs = allocs or require "luaproxy"
local path = os.getenv("PYCALLOCS_TEST_LIBS") .. "/copied_handles/copied_handles.so"

local f = io.open(path)
if not f then
    print("skipped: the fixture is built with Alaska only")
    return
end
f:close()
local m = allocs.load(path)
if not m.has_collector() then
    print("skipped: this Alaska has no collector, so nothing here is ever freed")
    return
end

local function settle(done, secs)
    local stop = os.clock() + (secs or 1)
    repeat collectgarbage(); m.collect() until done and done() or os.clock() > stop
end
local function gone(r)
    settle(function() return not m.live(r) end, 5)
    return not m.live(r)
end

-- Copies that come and go leave the counts as they were, give or take the last
-- ones, which a stack may still show.
local h = m.make_holder(m.make_node(7))
local r = m.raw(h.p)
local function copies(n)
    for _ = 1, n do
        local c = m.by_value(h)
        local d = m.holder(c)
        local e = m.nest({ y = 1, h = d })
    end
end
settle()
local before = m.count_in(h)
copies(50)
settle()
print(m.live(r), math.abs(m.count_in(h) - before) <= 6)

-- release() lets go of what the struct refers to.
h:release()
print(gone(r))

-- A copy holds what it refers to.
h = m.make_holder(m.make_node(8))
r = m.raw(h.p)
local c = m.by_value(h)
m.drop(h)
settle()
print(m.live(r), c.p.value)

-- A slot of a C object that moves holds what Lua knows until C clears it.
local b = m.make_big()
r = m.raw_big(b)
m.hold_big(b)
local at = m.slot_at()
m.move_holder()
print(m.slot_at() ~= at)
m.free_big(b)
b = nil
settle()
print(m.live(r))
m.let_go()
print(gone(r))
