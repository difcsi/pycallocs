-- A Lua host loading a uniqtype-mode Lua stub library: linkpy_uq refuses
-- it, as the auditor refuses a same-language linkstub, and the next load
-- refuses it the same way. The test passes on the texts.
local linkpy = require("linkpy")
local ok, err = pcall(linkpy.load, "mytest")
assert(not ok, "unexpectedly loaded a Lua callee into a Lua host")
print("refused: " .. tostring(err))
local again, err2 = pcall(linkpy.load, "mytest")
assert(not again and err2 == err, "not refused the same way again: " .. tostring(err2))
print("refused again")
