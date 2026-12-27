-- A proxy made while its object's previous proxy awaits finalization holds the
-- object by itself: the dead proxy's __gc must not drop the live one's hold.
-- The cache entry of a proxy being finalized is cleared before its __gc runs,
-- so a finalizer that runs first (the helper's, set up later) makes a new one.
local allocs = allocs or require "luaproxy"
local fixtures = os.getenv("PYCALLOCS_TEST_LIBS")

local s = allocs.load(fixtures .. "/successor/successor.so")

local successor
local cell = s.make_cell(42)
setmetatable({}, {__gc = function() successor = s.kept_cell() end})
cell = nil
collectgarbage(); collectgarbage()
print(successor ~= nil)

-- C drops its reference; the live proxy still holds the object
print(s.free_kept(), successor.value)
