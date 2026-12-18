-- A Lua host whose arguments do not convert, into a uniqtype-mode Python
-- library (lua_calls_py_point's): each call raises without reaching Python,
-- and the module takes the next call. The test passes on the texts.
local linkpy = require("linkpy")
local m = linkpy.load("shapes")
local calls = {
    function() return m.make_point("three", 4) end,
    function() return m.describe({x = "three", y = 4}) end,
    function() return m.make_point(1) end,
}
for _, call in ipairs(calls) do
    local ok, err = pcall(call)
    assert(not ok, "converted an argument that does not fit")
    print("refused: " .. tostring(err))
end
print("then " .. m.describe(m.make_point(3, 4)))
