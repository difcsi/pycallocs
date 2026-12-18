-- Loader for linkpy cross-language modules, Lua-host side (linkpy.py's twin).
-- Run the host program under the CALLEE language's LD_AUDIT auditor with
-- LINKPY_HOST_LANG=lua and HOST_TEMPLATE_PATH set; then:
--
--   local linkpy = require("linkpy")
--   local mytest = linkpy.load("mytest")
--   print(mytest.divide(6, 3))
--
-- package.loadlib dlopens the stub init library (the auditor redirects it to
-- the JIT-compiled liblinkstub.so) and returns its luaopen_linkstub, which we
-- call with the host's lua_State; it registers every foreign module in
-- package.loaded (so plain require() works afterwards too) and returns
-- { modname = table, ... }.
--
-- A uniqtype-mode init library (it defines linkpy_uniqtype_mode) loads as
-- itself, under the liballocs preload and no auditor: the linkpy_uq C module
-- loads it and registers its modules instead, calling through the library's
-- own closures.

local M = {}

local reg
-- path -> the error its registration raised: a refused library is refused
-- again, not half-registered.
local refused = {}

-- linkpy_uq.register(path): { modname = table, ... }, or nil if the library
-- is not a uniqtype-mode one or linkpy_uq is not on package.cpath. It opens
-- the library RTLD_LOCAL and makes it global only once it accepted it, so a
-- refused one exports nothing over the host. (A package.loadlib probe could
-- not: loadlib keeps a library's first handle, and its "*" below would then
-- not make a linkstub global.)
local function register_uniqtype(path)
    if not package.searchpath("linkpy_uq", package.cpath) then
        return nil
    end
    -- A linkpy_uq that does not load is refused as the library would be.
    local ok, r, why = pcall(function() return require("linkpy_uq").register(path) end)
    if not ok then
        refused[path] = r
        error(r, 0)
    end
    -- A library that does not load is not kept as refused: it may load later.
    if r == false then
        error(why, 0)
    end
    return r
end

function M.load(name, path)
    path = path or "./libinit.so"
    if refused[path] then
        error(refused[path], 0)
    end
    if not reg then
        reg = register_uniqtype(path)
    end
    if not reg then
        -- Link with RTLD_GLOBAL first ("*" mode): the linkstub's dependency
        -- (the callee VM's library) must be globally visible so extensions the
        -- callee VM dlopens later resolve their VM symbols -- e.g. the callee
        -- Python's `allocs` extension resolving Py* on the by-reference path.
        local ok, gerr = package.loadlib(path, "*")
        if not ok then
            -- Without the auditor the load may fail outright, or succeed on
            -- the abort-stub libinit.so -- the next loadlib catches that case.
            error("linkpy: cannot load " .. path .. ": " .. tostring(gerr) ..
                  " (is LD_AUDIT set to the callee auditor, with " ..
                  "LINKPY_HOST_LANG=lua and HOST_TEMPLATE_PATH?)")
        end
        local f, err = package.loadlib(path, "luaopen_linkstub")
        if not f and package.loadlib(path, "linkpy_uniqtype_mode") then
            error("linkpy: " .. path .. " is a uniqtype-mode stub library, and its host " ..
                  "module linkpy_uq is not on package.cpath")
        end
        if not f then
            error("linkpy: no luaopen_linkstub in " .. path .. ": " ..
                  tostring(err) .. " (is LD_AUDIT set to the callee auditor?)")
        end
        reg = f()
    end
    local mod = reg[name]
    if not mod then
        error("linkpy: no cross-language module '" .. tostring(name) .. "'")
    end
    return mod
end

return M
