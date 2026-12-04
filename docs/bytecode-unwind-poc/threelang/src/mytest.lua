-- The Lua part of the three-language trace. 'divide' is called from Python
-- through linkpy (it has the signature of tests/linker/cross/
-- py_calls_lua_divide, whose stub library this demo borrows) and reaches C
-- through the Lua VM's native-call entry point, by way of the test module
-- ../lua/unwtest.c.
local native = require("unwtest")

local M = {}

local function quotient(a, b)
    native()                    -- into C: the debugger stops in c_function()
    return a / b
end

---@param a integer
---@param b integer
---@return number
function M.divide(a, b)
    local q = quotient(a, b)
    return q
end

return M
