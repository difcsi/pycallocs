-- A Lua host loading a uniqtype-mode Lua stub library: linkpy_uq refuses
-- it, as the auditor refuses a same-language linkstub, before its symbols are
-- made global, and the next load refuses it the same way. A call from C into
-- its stubs then fails rather than start a second state: made in a child
-- (arg[1] "call") through a luaproxy function proxy. The test passes on the
-- texts.
local linkpy = require("linkpy")
local ok, err = pcall(linkpy.load, "mytest")
assert(not ok, "unexpectedly loaded a Lua callee into a Lua host")
if arg[1] == "call" then
    local lib = require("luaproxy").load("./libinit.so")
    io.stdout:flush()
    print("a call into the refused library returned " .. tostring(lib.twice(2)))
    os.exit(0)
end
print("refused: " .. tostring(err))
local again, err2 = pcall(linkpy.load, "mytest")
assert(not again and err2 == err, "not refused the same way again: " .. tostring(err2))
print("refused again")
-- package.loadlib("", ...) looks in the global scope (dlopen("")).
assert(package.loadlib("", "lua_pushnil"), "the global scope is not searched")
assert(not package.loadlib("", "linkpy_uq_callee_lang"), "the refused library's symbols are global")
print("not global")
io.stdout:flush()
local _, how, code = os.execute(string.format("%q %q call", arg[-1], arg[0]))
assert((how == "signal" and code == 6) or (how == "exit" and code == 134),
       "the call ended with " .. tostring(how) .. " " .. tostring(code))
print("call refused")
