-- A Lua host registering a uniqtype-mode library it refuses, twice: the
-- second register raises the same refusal, not an empty registration.
local uq = require("linkpy_uq")
local errors = {}
for i = 1, 2 do
    local ok, err = pcall(uq.register, "./libinit.so")
    assert(not ok, "registered")
    errors[i] = tostring(err)
end
assert(errors[2] == errors[1], "refused differently: " .. errors[2])
print("refused: " .. errors[1])
print("refused again")
