#include <luacpputils.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include "conv_lua.hpp"
#include "uqcore.hpp"
#include "uqhost.hpp"

// linkpy_uq: the uniqtype mode's Lua host module. linkpy.load hands it a
// uniqtype-mode stub library, and it makes one table in package.loaded per
// foreign module there, each function a C closure that converts by the
// function's liballocs type and ffi_calls the stub, whose closure is the
// callee runtime's (uqhost.hpp opens and binds the library). No liblua: the
// host interpreter's (lua -Wl,-E, or its shared liblua) is the one there
// is, as for any C module.
//
// A Lua error longjmps over C++ frames, skipping their destructors. So what
// can raise one (a conversion: out of memory, a metamethod) runs under
// lua_pcall in a function holding no C++ object, and the outermost function
// raises with lua_error only once its own C++ objects are gone.

using namespace linkpy::uq;
using host::Abi;

namespace {

// One per function, for the process's life, as its Function is: its
// closure's upvalue.
struct Callable
{
    Function *f;
    const Abi *abi;
};

constexpr std::size_t align16(std::size_t n) { return (n + 15) & ~std::size_t{15}; }

// One crossing, in call()'s frame: outside the lua_pcall, so a Lua error in
// a conversion skips none of it.
struct Crossing
{
    const Callable *c;
    void *ret;   // the return value (libffi writes a whole ffi_arg for a narrower integer)
    void **argv; // each argument's address, its value at it
    std::string err; // what a conversion refused
    std::size_t bad_arg = 0; // the argument it was, from 1; 0 for the result
    bool callee_failed = false;
    char callee[512]; // then: the callee runtime's error
};

// Under lua_pcall: [crossing, args...] -> the result, if any. A refused
// conversion leaves its text in err and returns nothing.
int cross(lua_State *L)
{
    Crossing &x = *static_cast<Crossing *>(lua_touserdata(L, 1));
    Function &f = *x.c->f;
    for (std::size_t i = 0; i < f.params.size(); ++i)
        if (!lua::from_lua(L, static_cast<int>(i) + 2, *f.params[i], x.argv[i], x.err))
        {
            x.bad_arg = i + 1;
            return 0;
        }
    // The host token: the handler takes it at entry, so an error there is
    // left for us to raise rather than abort.
    const Abi &abi = *x.c->abi;
    linkpy::lua::call_native(L, [&] {
        abi.host_enter();
        ffi_call(&f.cif, FFI_FN(f.fn), x.ret, x.argv);
        abi.host_leave();
    });
    if (abi.take_error(x.callee, sizeof x.callee))
    {
        x.callee_failed = true;
        return 0;
    }
    if (f.ret->kind == Kind::Void)
        return 0;
    return lua::to_lua(L, *f.ret, x.ret, x.err) ? 1 : 0;
}

// Every function's closure: one crossing, on the calling thread, as in the
// JIT bindings.
int call(lua_State *L)
{
    const Callable &c = *static_cast<const Callable *>(lua_touserdata(L, lua_upvalueindex(1)));
    luaL_checkstack(L, 2, nullptr);
    int status = LUA_OK;
    char text[1024];
    *text = '\0';
    {
        const Function &f = *c.f;
        const std::size_t n = f.params.size();
        // One block: the return value, each argument, then their addresses.
        std::size_t size = align16(std::max<std::size_t>(f.ret->size, sizeof(ffi_arg)));
        for (const TypeInfo *t : f.params)
            size += align16(t->size);
        size += n * sizeof(void *);
        alignas(16) unsigned char small[256];
        unsigned char *block = nullptr;
        if (lua_gettop(L) != static_cast<int>(n))
            std::snprintf(text, sizeof text, "linkpy: %s.%s expects %zu argument(s)", f.module, f.name, n);
        else if (!(block = size <= sizeof small ? small : static_cast<unsigned char *>(std::malloc(size))))
            std::snprintf(text, sizeof text, "linkpy: out of memory");
        else
        {
            Crossing x;
            x.c = &c;
            x.ret = block;
            x.argv = reinterpret_cast<void **>(block + size - n * sizeof(void *));
            unsigned char *p = block + align16(std::max<std::size_t>(f.ret->size, sizeof(ffi_arg)));
            for (std::size_t i = 0; i < n; p += align16(f.params[i]->size), ++i)
                x.argv[i] = p;
            lua_pushcfunction(L, cross);
            lua_insert(L, 1);
            lua_pushlightuserdata(L, &x);
            lua_insert(L, 2);
            status = lua_pcall(L, static_cast<int>(n) + 1, LUA_MULTRET, 0);
            if (status == LUA_OK && x.callee_failed)
                std::snprintf(text, sizeof text, "linkpy: ERROR: %s", x.callee);
            // The argument's name before what failed in it, as the Python
            // host's.
            else if (status == LUA_OK && x.bad_arg)
            {
                const char *e = x.err.c_str();
                if (std::strncmp(e, "linkpy: ", 8) == 0)
                    e += 8;
                std::snprintf(text, sizeof text, "linkpy: %s.%s: argument %zu: %s", f.module, f.name,
                              x.bad_arg, e);
            }
            else if (status == LUA_OK)
                std::snprintf(text, sizeof text, "%s", x.err.c_str());
            if (block != small)
                std::free(block);
        }
    }
    // A conversion's Lua error, as raised.
    if (status != LUA_OK)
        return lua_error(L);
    if (*text)
    {
        lua_pushstring(L, text);
        return lua_error(L);
    }
    return lua_gettop(L);
}

// The registration under lua_pcall: what register_lib made.
struct Registration
{
    const host::Modules *mods;
    Callable *calls; // one per function, in mods' order
};

// Under lua_pcall: [registration] -> { modname = table, ... }, each table in
// package.loaded too (a plain require() then finds it), or an error naming
// one already there, before any is set.
int make_modules(lua_State *L)
{
    const Registration &r = *static_cast<const Registration *>(lua_touserdata(L, 1));
    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE); // 2
    for (const auto &[name, fs] : *r.mods)
    {
        if (lua_getfield(L, 2, name.c_str()) != LUA_TNIL)
            return luaL_error(L, "linkpy: package.loaded['%s'] already exists; refusing to overwrite",
                              name.c_str());
        lua_pop(L, 1);
    }
    lua_newtable(L); // 3, the result
    Callable *c = r.calls;
    for (const auto &[name, fs] : *r.mods)
    {
        lua_createtable(L, 0, static_cast<int>(fs.size()));
        for (std::size_t i = 0; i < fs.size(); ++i, ++c)
        {
            lua_pushlightuserdata(L, c);
            lua_pushcclosure(L, call, 1);
            lua_setfield(L, -2, fs[i]->name);
        }
        lua_setfield(L, 3, name.c_str());
    }
    for (const auto &[name, fs] : *r.mods)
    {
        lua_getfield(L, 3, name.c_str());
        lua_setfield(L, 2, name.c_str());
    }
    return 1;
}

// Under lua_pcall: [std::string *] -> the string.
int push_text(lua_State *L)
{
    const std::string &s = *static_cast<const std::string *>(lua_touserdata(L, 1));
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

// register(path): binds the uniqtype-mode stub library at path and returns
// { modname = table, ... }, each table in package.loaded too; nil if it is
// not one, for linkpy.lua to load as a linkstub; false and why if it does
// not load, which a later register may. An error when the library or any of
// its functions is refused, with every line already "linkpy: ...".
int register_lib(lua_State *L)
{
    luaL_checkstring(L, 1);
    lua_settop(L, 1);
    luaL_checkstack(L, 3, nullptr);
    enum { Return, NotLoaded, Raise, OutOfMemory } outcome = Raise;
    {
        const char *path = lua_tostring(L, 1);
        std::string text;
        try
        {
            auto abi = std::make_unique<Abi>();
            host::Modules mods;
            switch (host::open(path, "lua", "Lua", *abi, mods, text))
            {
            case host::Opened::NotUniqtype:
                lua_pushnil(L);
                outcome = Return;
                break;
            case host::Opened::NotLoaded:
                outcome = NotLoaded;
                break;
            case host::Opened::Refused:
                break;
            case host::Opened::Library:
            {
                std::size_t n = 0;
                for (const auto &[name, fs] : mods)
                    n += fs.size();
                auto calls = std::make_unique<Callable[]>(n);
                Callable *c = calls.get();
                for (const auto &[name, fs] : mods)
                    for (Function *f : fs)
                        *c++ = {f, abi.get()};
                // For the process's life, as the closures that use them,
                // which a failed make_modules may have left in package.loaded.
                Registration r{&mods, calls.release()};
                abi.release();
                lua_pushcfunction(L, make_modules);
                lua_pushlightuserdata(L, &r);
                if (lua_pcall(L, 1, 1, 0) == LUA_OK)
                    outcome = Return;
                break;
            }
            }
        }
        catch (const std::bad_alloc &)
        {
            outcome = OutOfMemory;
        }
        if (outcome == NotLoaded)
            lua_pushboolean(L, 0);
        // Refused or not loaded: the text, or Lua's out-of-memory error
        // making it, which a NotLoaded raises.
        if ((outcome == Raise || outcome == NotLoaded) && !text.empty())
        {
            lua_pushcfunction(L, push_text);
            lua_pushlightuserdata(L, &text);
            if (lua_pcall(L, 1, 1, 0) != LUA_OK)
                outcome = Raise;
        }
    }
    if (outcome == NotLoaded)
        return 2;
    if (outcome == OutOfMemory)
        return luaL_error(L, "linkpy: out of memory");
    if (outcome == Raise)
        return lua_error(L);
    return 1;
}

} // namespace

extern "C" __attribute__((visibility("default"))) int luaopen_linkpy_uq(lua_State *L)
{
    static const luaL_Reg fns[] = {{"register", register_lib}, {nullptr, nullptr}};
    luaL_newlib(L, fns);
    return 1;
}
