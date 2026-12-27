-- An Alaska object liballocs has no type for, reached only through a pointer:
-- its base proxy (a byte array) holds it.
local allocs = allocs or require "luaproxy"
local path = os.getenv("PYCALLOCS_TEST_LIBS") .. "/gc_handle_hold/gc_handle_hold.so"

local f = io.open(path)
if not f then
    print("skipped: the fixture is built with Alaska only")
    return
end
f:close()
local m = allocs.load(path)
if not m.has_collector() then
    print("skipped: this Alaska has no collector, so a proxy's hold is for good")
    return
end

local function collect_for(secs, done)
    collectgarbage(); collectgarbage()
    local stop = os.clock() + secs
    while not done() and os.clock() < stop do m.collect() end
end
local function collect_until(done) collect_for(5, done) end
local function collect_wait() collect_for(1, function() return false end) end

local c = m.untyped_cell()[1]
local r = m.raw_untyped()
print(m.untyped_has_type())
m.free_untyped(); collect_wait()
print(m.live(r))
print(m.through(c))
c = nil; collect_until(function() return not m.live(r) end)
print(m.live(r))
