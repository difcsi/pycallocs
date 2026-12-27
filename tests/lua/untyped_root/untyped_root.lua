local allocs = allocs or require "luaproxy"
local fixtures = os.getenv("PYCALLOCS_TEST_LIBS")
local m = allocs.load(fixtures .. "/untyped_root/untyped_root.so")
local v = m.keep(m.pair{a = 3, b = 4})   -- C's pointer only; Lua views the block
collectgarbage(); collectgarbage()
print(m.kept_a())
m.store(m.pair{a = 5, b = 6})            -- written after Lua viewed the block
collectgarbage(); collectgarbage()
print(m.kept_a())
print(v ~= nil)
