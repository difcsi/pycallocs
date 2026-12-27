-- A proxy of an interior address, read through a pointer cell, must not let go
-- of the object its base proxy holds.
local allocs = allocs or require "luaproxy"
local fixtures = os.getenv("PYCALLOCS_TEST_LIBS")

local m = allocs.load(fixtures .. "/inner_hold/inner_hold.so")

local p = m.make_pair()
local c = m.pair_cell(p)
if m.handles() then
    print("skipped: Alaska objects are gc_handle_hold's")
    return
end
m.free_pair(p)               -- C lets go; Lua's p still holds it
c = nil
collectgarbage(); collectgarbage()
print(p.a, p.b)       -- freed memory reads as anything else

c = m.cell_chain()           -- the middle cell's proxy holds the middle cell
m.free_middle()
collectgarbage(); collectgarbage()
print(m.through_cell(c))

c = m.untyped_cell()         -- untyped: the interior proxy holds the block itself
m.free_block()
collectgarbage(); collectgarbage()
print(m.through(c))
