#define _GNU_SOURCE
/* Lua C module replicating linkpy::lua::ptr_from_proxy (linker/lua/luacpputils.cpp)
 * step by step, for measuring its parts. Not a fix: a copy for timing.
 *   full(p)        the whole sequence, as the host wrapper runs it per call
 *                  (stock Lua: package.loaded lookup, address_of via pcall)
 *   require_only(p) getglobal "require" + pushstring + pcall(require "luaproxy") + settop
 *   getfield_only  require as above + getfield address_of + remove (no address_of call)
 *   addr_cached(p) pcall(address_of, p) with address_of looked up once (registry)
 *   addr_direct(p) address_of called with lua_call instead of lua_pcall, cached
 *   noop(p)        a C function that returns its argument count (baseline) */
#include <lua.h>
#include <lauxlib.h>
#include <stdint.h>
#include <dlfcn.h>
static int ref_addr = LUA_NOREF;
static int full(lua_State *L)
{
    int abs_idx = lua_absindex(L, 1), base = lua_gettop(L);
    /* package.loaded.luaproxy as ptr_from_proxy finds it now; require only
     * when that entry is not a table */
    if (lua_getfield(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE) == LUA_TTABLE)
        lua_getfield(L, -1, "luaproxy");
    else
        lua_pushnil(L);
    lua_remove(L, -2);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_getglobal(L, "require"); lua_pushstring(L, "luaproxy");
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) return lua_error(L);
    }
    lua_getfield(L, -1, "address_of"); lua_remove(L, -2);
    if (!lua_isfunction(L, -1)) return luaL_error(L, "no address_of");
    lua_pushvalue(L, abs_idx);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) return lua_error(L);
    void *addr = (void *)(uintptr_t) lua_tointeger(L, -1);
    lua_settop(L, base);
    lua_pushinteger(L, (lua_Integer)(uintptr_t) addr); return 1;
}
static int require_only(lua_State *L)
{
    int base = lua_gettop(L);
    lua_getglobal(L, "require"); lua_pushstring(L, "luaproxy");
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) return lua_error(L);
    lua_settop(L, base); return 0;
}
static int getfield_only(lua_State *L)
{
    int base = lua_gettop(L);
    lua_getglobal(L, "require"); lua_pushstring(L, "luaproxy");
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) return lua_error(L);
    lua_getfield(L, -1, "address_of"); lua_remove(L, -2);
    lua_settop(L, base); return 0;
}
static void ensure_ref(lua_State *L)
{
    if (ref_addr != LUA_NOREF) return;
    lua_getglobal(L, "require"); lua_pushstring(L, "luaproxy"); lua_call(L, 1, 1);
    lua_getfield(L, -1, "address_of"); lua_remove(L, -2);
    ref_addr = luaL_ref(L, LUA_REGISTRYINDEX);
}
static int addr_cached(lua_State *L)
{
    ensure_ref(L);
    int base = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref_addr); lua_pushvalue(L, 1);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) return lua_error(L);
    lua_Integer a = lua_tointeger(L, -1); lua_settop(L, base);
    lua_pushinteger(L, a); return 1;
}
static int addr_direct(lua_State *L)
{
    ensure_ref(L);
    int base = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref_addr); lua_pushvalue(L, 1);
    lua_call(L, 1, 1);
    lua_Integer a = lua_tointeger(L, -1); lua_settop(L, base);
    lua_pushinteger(L, a); return 1;
}
static int noop(lua_State *L) { lua_pushinteger(L, lua_gettop(L)); return 1; }
static int queries(lua_State *L)
{
    unsigned long *q = dlsym(RTLD_DEFAULT, "__liballocs_hit_heap_case");
    lua_pushinteger(L, q ? (lua_Integer) *q : -1); return 1;
}
int luaopen_ptrprobe(lua_State *L)
{
    luaL_Reg f[] = {{"full", full}, {"require_only", require_only}, {"getfield_only", getfield_only},
        {"addr_cached", addr_cached}, {"addr_direct", addr_direct}, {"noop", noop},
        {"queries", queries}, {NULL, NULL}};
    luaL_newlib(L, f); return 1;
}
