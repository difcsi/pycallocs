-- A dead proxy whose successor was released before its __gc ran must not let
-- go of an allocation that has since come to cover its address: liballocs
-- detaches the policy from whatever allocation contains the address.
local native = allocs ~= nil   -- the forked VM: a Foreign has no __gc
local allocs = allocs or require "luaproxy"
local fixtures = os.getenv("PYCALLOCS_TEST_LIBS")

local s = allocs.load(fixtures .. "/successor/successor.so")

if s.handles() then
    print("skipped: the cover case needs glibc's chunk layout")
    return
end
-- An object awaiting finalization stays a weak key until it is collected: the
-- helper sees whether p's __gc is still to run when it releases the successor.
local n, old, pending
local p = s.make_neighbours()
local weak = setmetatable({[p] = true}, {__mode = "k"})
setmetatable({}, {__gc = function()
    old = next(weak)
    pending = pcall(function() return old.value end)
    s.kept_big():release()
    n = s.cover()
    n.value = 99
end})
p = nil
collectgarbage(); collectgarbage()
print(native or pending, native or not pcall(function() return old.value end))
print(s.covers())

-- C frees the cover; Lua's n still holds it
s.free_cover(); s.scribble()
print(n.value)
