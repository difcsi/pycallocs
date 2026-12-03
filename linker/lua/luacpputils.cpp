#include <luacpputils.hpp>
#include <cstdint>
#include <stdexcept>
#include <string>

// The Lua sibling of pycpputils.cpp: VM lifecycle + module resolution. The
// marshalling templates (lua_to / push_value / run_function) live in the header
// so the runtime-generated linkstub can instantiate them; this file holds the
// non-template glue. One lua_State is created lazily and shared per shared
// object; the auditor's link-time check makes its own (new_state).

namespace linkpy::lua {

namespace {
lua_State *g_L = nullptr;
}

// package[field] from the variable `var` as `env` sees it, as luaL_openlibs
// sets it from getenv: the versioned name first, a ";;" in it standing for
// the default, which package[field] holds.
static void set_search_path(lua_State *L, const char *field, const char *var,
                            const char *(*env)(const char *))
{
    const char *value = env((std::string(var) + LUA_VERSUFFIX).c_str());
    if (value == nullptr)
        value = env(var);
    if (value == nullptr)
        return;
    std::string path = value;
    const std::size_t mark = path.find(";;");
    lua_getglobal(L, "package");
    if (mark != std::string::npos)
    {
        lua_getfield(L, -1, field);
        const char *dft = lua_tostring(L, -1);
        std::string with = path.substr(0, mark);
        if (mark > 0)
            with += ';';
        with += dft != nullptr ? dft : "";
        if (mark + 2 < path.size())
            with += ";" + path.substr(mark + 2);
        path = with;
        lua_pop(L, 1);
    }
    lua_pushstring(L, path.c_str());
    lua_setfield(L, -2, field);
    lua_pop(L, 1);
}

lua_State *new_state(const char *(*env)(const char *))
{
    lua_State *L = luaL_newstate();
    if (L == nullptr)
        return nullptr;
    if (env != nullptr)
    {
        lua_pushboolean(L, 1);
        lua_setfield(L, LUA_REGISTRYINDEX, "LUA_NOENV");
    }
    luaL_openlibs(L);
    if (env != nullptr)
    {
        set_search_path(L, "path", "LUA_PATH", env);
        set_search_path(L, "cpath", "LUA_CPATH", env);
    }

    // Make the linked Lua modules importable by a bare `require("mod")`. They
    // live in ./src (the test harness symlinks the module directory there),
    // mirroring how pycpputils.cpp adds "src" to sys.path. Prepend our search
    // templates so require finds ./src/mod.lua.
    static const char *kPathSetup =
        "package.path = 'src/?.lua;src/?/init.lua;./?.lua;' .. package.path";
    if (luaL_dostring(L, kPathSetup) != LUA_OK)
    {
        lua_close(L);
        return nullptr;
    }
    return L;
}

// package[field] with `templates` appended.
static void append_search_path(lua_State *L, const char *field, const std::string &templates)
{
    lua_getglobal(L, "package");
    lua_getfield(L, -1, field);
    const char *now = lua_tostring(L, -1);
    std::string path = now != nullptr && *now != '\0' ? std::string(now) + ";" : "";
    lua_pop(L, 1);
    path += templates;
    lua_pushstring(L, path.c_str());
    lua_setfield(L, -2, field);
    lua_pop(L, 1);
}

void add_module_dir(lua_State *L, const char *dir)
{
    const std::string d = dir;
    append_search_path(L, "path", d + "/?.lua;" + d + "/?/init.lua");
    append_search_path(L, "cpath", d + "/?.so");
}

void init_lua()
{
    if (g_L != nullptr)
        return;
    g_L = new_state();
    if (g_L == nullptr)
        throw std::runtime_error("init_lua: cannot create the Lua state");
}

lua_State *lua_state()
{
    if (g_L == nullptr)
        init_lua();
    return g_L;
}

void close_lua()
{
    if (g_L != nullptr)
    {
        lua_close(g_L);
        g_L = nullptr;
    }
}

// Push module.function and return true, or leave the stack as it was and
// return false, with the reason in *why when given.
static bool find_module_function(lua_State *L, const char *module,
                                 const char *function, std::string *why)
{
    const int base = lua_gettop(L);

    // The live package.loaded entry: two table lookups, no call. Not loaded
    // (the first call, or something dropped it): require it, which also
    // reports why when it can't.
    if (lua_getfield(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) == LUA_TTABLE)
        lua_getfield(L, -1, module);          // [loaded, modval]
    else
        lua_pushnil(L);                       // [?, nil]
    lua_remove(L, -2);                        // [modval]
    if (!lua_toboolean(L, -1))
    {
        lua_pop(L, 1);                        // []
        lua_getglobal(L, "require");          // [require]
        lua_pushstring(L, module);            // [require, "module"]
        if (lua_pcall(L, 1, 1, 0) != LUA_OK)  // -> [errobj] on failure
        {
            if (why != nullptr)
                *why = std::string("Failed to require module '") + module + "': "
                       + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_settop(L, base);
            return false;
        }
    }

    // The module value. Idiomatically a table of functions; index it.
    // Otherwise fall back to a global of that name (modules that just define
    // globals).
    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, function);        // [modval, fn]
        lua_remove(L, -2);                    // [fn]
    }
    else
    {
        lua_pop(L, 1);                        // []
        lua_getglobal(L, function);           // [fn?]
    }

    if (!lua_isfunction(L, -1))
    {
        if (why != nullptr)
            *why = std::string("Function '") + function + "' not found in module '"
                   + module + "'";
        lua_settop(L, base);
        return false;
    }
    return true;
}

void push_module_function(lua_State *L, const char *module, const char *function)
{
    std::string why;
    if (!find_module_function(L, module, function, &why))
        throw std::runtime_error(why);
}

// Bridge for by-reference (pointer) arguments: the Lua dual of pycpputils.cpp's
// proxy_from_c_ptr. Resolving luaproxy through require() (rather than linking
// it) keeps the linkstub free of a luaproxy dependency unless a pointer
// argument is actually marshalled; require() caches in package.loaded, so
// repeat calls are cheap. On success the proxy is left on the stack top.
void push_proxy_from_c_ptr(lua_State *L, const void *ptr)
{
    const int base = lua_gettop(L);

    lua_getglobal(L, "require");                      // [require]
    lua_pushstring(L, "luaproxy");                    // [require, "luaproxy"]
    if (lua_pcall(L, 1, 1, 0) != LUA_OK)              // -> [luaproxy] or [err]
    {
        std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_settop(L, base);
        throw std::runtime_error(
            "push_proxy_from_c_ptr: cannot require 'luaproxy' (is LUA_CPATH "
            "set and the liballocs runtime loaded?): " + msg);
    }

    lua_getfield(L, -1, "proxy_from_address");        // [luaproxy, fn]
    lua_remove(L, -2);                                // [fn]
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, base);
        throw std::runtime_error(
            "push_proxy_from_c_ptr: luaproxy has no proxy_from_address");
    }

    lua_pushinteger(L, static_cast<lua_Integer>(
        reinterpret_cast<uintptr_t>(ptr)));           // [fn, addr]
    if (lua_pcall(L, 1, 1, 0) != LUA_OK)              // -> [proxy] or [err]
    {
        // Raised when liballocs has no proxyable type at the address --
        // mirroring the Python path's "cannot proxy pointer argument".
        std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_settop(L, base);
        throw std::runtime_error("push_proxy_from_c_ptr: " + msg);
    }
    // [proxy] stays on the stack for the caller (push_arg).
}

// Inverse bridge for by-reference arguments arriving FROM a Lua host: the
// proxy's underlying address via luaproxy's address_of (or, on the fork, a
// native foreign value's address directly). The stack is restored
// to its entry state before returning (or throwing).
void *ptr_from_proxy(lua_State *L, int idx)
{
    const int abs_idx = lua_absindex(L, idx);
    const int base = lua_gettop(L);

#ifdef LUA_TFOREIGN
    // The contrib/lua fork: a native foreign value carries its address.
    if (lua_isforeign(L, abs_idx))
        return lua_toforeignaddr(L, abs_idx);
#endif

    // The live package.loaded entry: two table lookups, no call. Not loaded
    // (the first call, or something dropped it): require it.
    if (lua_getfield(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) == LUA_TTABLE)
        lua_getfield(L, -1, "luaproxy");              // [loaded, mod]
    else
        lua_pushnil(L);                               // [?, nil]
    lua_remove(L, -2);                                // [mod]
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);                                // []
        lua_getglobal(L, "require");                  // [require]
        lua_pushstring(L, "luaproxy");                // [require, "luaproxy"]
        if (lua_pcall(L, 1, 1, 0) != LUA_OK)          // -> [luaproxy] or [err]
        {
            std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
            lua_settop(L, base);
            throw std::runtime_error(
                "ptr_from_proxy: cannot require 'luaproxy' (is LUA_CPATH set and "
                "the liballocs runtime loaded?): " + msg);
        }
    }

    lua_getfield(L, -1, "address_of");                // [luaproxy, fn]
    lua_remove(L, -2);                                // [fn]
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, base);
        throw std::runtime_error(
            "ptr_from_proxy: luaproxy has no address_of (rebuild luaproxy.so)");
    }

    lua_pushvalue(L, abs_idx);                        // [fn, proxy]
    if (lua_pcall(L, 1, 1, 0) != LUA_OK)              // -> [addr] or [err]
    {
        std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_settop(L, base);
        throw std::runtime_error("ptr_from_proxy: " + msg +
                                 " (by-reference arguments must be luaproxy "
                                 "proxies over liballocs-typed C memory)");
    }
    void *addr = reinterpret_cast<void *>(
        static_cast<uintptr_t>(lua_tointeger(L, -1)));
    lua_settop(L, base);
    return addr;
}

} // namespace linkpy::lua
