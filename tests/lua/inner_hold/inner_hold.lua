-- A proxy of an interior address, read through a pointer cell, must not let go
-- of the object its base proxy holds.
local native = allocs ~= nil   -- the forked VM
local allocs = allocs or require "luaproxy"
local fixtures = os.getenv("PYCALLOCS_TEST_LIBS")

local m = allocs.load(fixtures .. "/inner_hold/inner_hold.so")

local p = m.make_pair()
local a = m.pair_addr(p)
local c = m.pair_cell(p)
-- liballocs' allocation-site lookup returns the nearest site at or below the
-- address, so Alaska, whose strdup is compiled in, types the untyped blocks:
-- their checks are printed, not made.
local mistyped = m.handles()
if mistyped and native then
    print("skipped: liballocs' allocation-site lookup returns the nearest site at or below the address, so Alaska types the untyped blocks, and the forked VM's collector walks their bytes as pointers")
    return
end
if m.handles() and not m.has_collector() then
    print("skipped: this Alaska has no collector, so a proxy's hold is for good")
    return
end
local e = c[1]
m.free_pair(p)               -- C lets go; Lua's p still holds it
e, c = nil, nil
collectgarbage(); collectgarbage()
print(m.freed(a))
print(p.a, p.b)       -- freed memory reads as anything else
m.pair_cell(m.make_pair())   -- C's cell lets go of p too
p = nil
collectgarbage(); collectgarbage()
if m.handles() then          -- freed by Alaska's collector, not at once
    local stop = os.clock() + 5
    while not m.freed(a) and os.clock() < stop do m.collect() end
end
print(pcall(allocs.proxy_from_address, a) and "held" or "freed")

c = m.cell_chain()[1]        -- the middle cell's proxy holds the middle cell
m.free_middle()
collectgarbage(); collectgarbage()
print(m.through_cell(c))

c = m.untyped_cell()[1]      -- anchors the untyped block's base proxy, which holds it
m.free_block()
collectgarbage(); collectgarbage()
print(m.through(c))

local p2 = m.make_pair()
c = m.pair_cell(p2)          -- a pointer-typed block: its own proxy
print(c[1][1], rawequal(m.pair_cell(p2), c))
local n = m.null_cell()      -- pointer-typed block holding NULL
print(n[1], rawequal(m.null_cell(), n))
local v = m.untyped_void()   -- void * into the untyped block, offset 4
print(mistyped or m.addr_of(v) == m.block_addr() + 4)
local v0 = m.untyped_void_base()   -- at offset 0: a void *, not the block's base proxy
print(mistyped and 0 or #v0, m.addr_of(v0) == m.block_addr())
print(not mistyped and pcall(allocs.proxy_from_address, m.block_addr()) and "no error" or "error")
