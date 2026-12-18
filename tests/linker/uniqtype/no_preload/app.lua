-- A Lua host loading a uniqtype-mode stub library without the liballocs
-- preload: linkpy.load raises the refusal, and the script goes on. The test
-- passes on the texts.
local linkpy = require("linkpy")
local ok, err = pcall(linkpy.load, arg[1])
assert(not ok, "loaded without the liballocs preload")
print("refused: " .. tostring(err))
print("still running")
