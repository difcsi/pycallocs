#include "conv_lua.hpp"
#include <luacpputils.hpp>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace linkpy::uq::lua {

namespace {

const char *kind_name(Kind k)
{
    switch (k)
    {
    case Kind::Void: return "void";
    case Kind::Bool: return "_Bool";
    case Kind::SInt: case Kind::UInt: return "integer";
    case Kind::Float: return "floating-point";
    case Kind::CharPtr: return "char *";
    case Kind::Pointer: return "pointer";
    case Kind::Struct: return "struct";
    case Kind::CharArray: return "char array";
    case Kind::Unsupported: break;
    }
    return "unsupported";
}

// err = the formatted text; false. Out of memory keeps what err held.
[[gnu::format(printf, 2, 3)]] bool failed(std::string &err, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    try
    {
        err = buf;
    }
    catch (...)
    {
    }
    return false;
}

// Kinds resolve refuses (void but as a return, unsupported ones).
bool refused(const TypeInfo &t, const char *way, std::string &err)
{
    return failed(err, "linkpy: a %s value cannot cross %s", kind_name(t.kind), way);
}

template <typename T>
T load(const void *src)
{
    T v;
    std::memcpy(&v, src, sizeof v);
    return v;
}

template <typename T>
void store(void *dst, T v)
{
    std::memcpy(dst, &v, sizeof v);
}

// As lua_to<int>: an integer, or a number truncated; the low t.size bytes,
// as the Python path's from_py. Past the C type's 64-bit range it is an
// error, not a wrap.
bool int_from_lua(lua_State *L, int idx, const TypeInfo &t, void *dst, std::string &err)
{
    const bool is_signed = t.kind == Kind::SInt;
    std::uint64_t v;
    int ok;
    const lua_Integer i = lua_tointegerx(L, idx, &ok);
    if (ok)
    {
        // Lua has no unsigned integers: a 64-bit one crosses as its bits.
        if (!is_signed && i < 0 && t.size < 8)
            return failed(err, "linkpy: %lld does not fit an unsigned C integer", static_cast<long long>(i));
        v = static_cast<std::uint64_t>(i);
    }
    else
    {
        const lua_Number d = lua_tonumberx(L, idx, &ok);
        if (!ok)
            return failed(err, "linkpy: expected an integer or a number for a C integer, got %s",
                          luaL_typename(L, idx));
        // 2^63 and 2^64 are exact doubles; NaN fails both.
        if (is_signed ? !(d >= -0x1p63 && d < 0x1p63) : !(d > -1.0 && d < 0x1p64))
            return failed(err, "linkpy: %g does not fit a%s C integer", static_cast<double>(d),
                          is_signed ? "" : "n unsigned");
        v = is_signed ? static_cast<std::uint64_t>(static_cast<std::int64_t>(d)) : static_cast<std::uint64_t>(d);
    }
    switch (t.size)
    {
    case 1: store(dst, static_cast<std::uint8_t>(v)); return true;
    case 2: store(dst, static_cast<std::uint16_t>(v)); return true;
    case 4: store(dst, static_cast<std::uint32_t>(v)); return true;
    case 8: store(dst, v); return true;
    }
    return failed(err, "linkpy: a %u-byte C integer", t.size);
}

// As T_to_PyObject's struct: a table, one field per member.
bool struct_to_lua(lua_State *L, const TypeInfo &t, const char *src, std::string &err)
{
    // The table and a member's value, at each level of nesting.
    if (!lua_checkstack(L, 2))
        return failed(err, "linkpy: Lua stack overflow");
    lua_createtable(L, 0, static_cast<int>(t.members.size()));
    for (const Member &m : t.members)
    {
        if (!to_lua(L, *m.type, src + m.offset, err))
        {
            lua_pop(L, 1);
            return false;
        }
        lua_setfield(L, -2, m.name);
    }
    return true;
}

// A string of at most N bytes, the tail zeroed, so a char[N] reaches C
// NUL-terminated. field is the member's name, for the message.
bool array_from_lua(lua_State *L, int idx, const TypeInfo &t, char *dst, const char *field, std::string &err)
{
    // Only a string, as the Python path takes only bytes, not a number's
    // digits.
    if (lua_type(L, idx) != LUA_TSTRING)
        return failed(err, "field '%s' must be a string, got %s", field, luaL_typename(L, idx));
    std::size_t n;
    const char *s = lua_tolstring(L, idx, &n);
    if (n > t.length)
        return failed(err, "field '%s': %zu bytes do not fit a char[%u]", field, n, t.length);
    std::memcpy(dst, s, n);
    std::memset(dst + n, 0, t.length - n);
    return true;
}

// As lua_to's aggregate: lua_getfield per member, so a metatable's __index
// counts. Only a struct with padding of its own is cleared first; the
// members cover the rest.
bool struct_from_lua(lua_State *L, int idx, const TypeInfo &t, char *dst, std::string &err)
{
    if (!lua_istable(L, idx))
        return failed(err, "linkpy: expected a table for a C struct, got %s", luaL_typename(L, idx));
    if (!lua_checkstack(L, 1))
        return failed(err, "linkpy: Lua stack overflow");
    const int table = lua_absindex(L, idx);
    if (t.has_padding)
        std::memset(dst, 0, t.size);
    for (const Member &m : t.members)
    {
        lua_getfield(L, table, m.name);
        bool ok;
        if (m.type->kind == Kind::CharArray)
            ok = array_from_lua(L, -1, *m.type, dst + m.offset, m.name, err);
        // Its bytes are the string's, which a result's member outlives. The
        // JIT path cannot convert one either.
        else if (m.type->kind == Kind::CharPtr)
            ok = failed(err, "field '%s': a char * member cannot cross from Lua", m.name);
        else if (!(ok = from_lua(L, -1, *m.type, dst + m.offset, err)))
        {
            // The member's name before what failed in it, as conv_py's
            // prefix_error.
            std::string inner;
            inner.swap(err);
            const char *rest = inner.c_str();
            if (std::strncmp(rest, "linkpy: ", 8) == 0)
                rest += 8;
            failed(err, "linkpy: field '%s': %s", m.name, rest);
        }
        lua_pop(L, 1);
        if (!ok)
            return false;
    }
    return true;
}

} // namespace

bool to_lua(lua_State *L, const TypeInfo &t, const void *src, std::string &err)
{
    switch (t.kind)
    {
    case Kind::Bool: lua_pushboolean(L, load<std::uint8_t>(src) != 0); return true;
    case Kind::SInt:
        switch (t.size)
        {
        case 1: lua_pushinteger(L, load<std::int8_t>(src)); return true;
        case 2: lua_pushinteger(L, load<std::int16_t>(src)); return true;
        case 4: lua_pushinteger(L, load<std::int32_t>(src)); return true;
        case 8: lua_pushinteger(L, load<std::int64_t>(src)); return true;
        }
        break;
    // A 64-bit one past 2^63 as Lua's negative integer of the same bits
    // (math.ult's view), which from_lua takes back.
    case Kind::UInt:
        switch (t.size)
        {
        case 1: lua_pushinteger(L, load<std::uint8_t>(src)); return true;
        case 2: lua_pushinteger(L, load<std::uint16_t>(src)); return true;
        case 4: lua_pushinteger(L, load<std::uint32_t>(src)); return true;
        case 8: lua_pushinteger(L, static_cast<lua_Integer>(load<std::uint64_t>(src))); return true;
        }
        break;
    case Kind::Float:
        if (t.size == 4)
        {
            lua_pushnumber(L, load<float>(src));
            return true;
        }
        if (t.size == 8)
        {
            lua_pushnumber(L, load<double>(src));
            return true;
        }
        break;
    // As push_arg's char *: a string, NULL as nil.
    case Kind::CharPtr:
    {
        const char *s = load<const char *>(src);
        if (s)
            lua_pushstring(L, linkpy::lua::c_address(s));
        else
            lua_pushnil(L);
        return true;
    }
    // As push_arg's pointer: a luaproxy proxy over the pointee, so Lua's
    // writes reach C; NULL as nil. push_proxy_from_c_ptr throws, and nothing
    // may unwind out of here.
    case Kind::Pointer:
    {
        const void *p = load<const void *>(src);
        if (!p)
        {
            lua_pushnil(L);
            return true;
        }
        try
        {
            linkpy::lua::push_proxy_from_c_ptr(L, p);
            return true;
        }
        catch (const std::exception &e)
        {
            return failed(err, "%s", e.what());
        }
    }
    case Kind::Struct: return struct_to_lua(L, t, static_cast<const char *>(src), err);
    // Whole, as the Python path's bytes: a length member, if any, says how
    // much counts.
    case Kind::CharArray: lua_pushlstring(L, static_cast<const char *>(src), t.length); return true;
    default: return refused(t, "into Lua", err);
    }
    return failed(err, "linkpy: a %u-byte C %s", t.size, kind_name(t.kind));
}

bool from_lua(lua_State *L, int idx, const TypeInfo &t, void *dst, std::string &err)
{
    switch (t.kind)
    {
    // As lua_to<bool>: any value's truth.
    case Kind::Bool: store(dst, static_cast<std::uint8_t>(lua_toboolean(L, idx) != 0)); return true;
    case Kind::SInt:
    case Kind::UInt: return int_from_lua(L, idx, t, dst, err);
    case Kind::Float:
    {
        int ok;
        const lua_Number d = lua_tonumberx(L, idx, &ok);
        if (!ok)
            return failed(err, "linkpy: expected a number for a C %s, got %s",
                          t.size == 4 ? "float" : "double", luaL_typename(L, idx));
        if (t.size == 4)
            store(dst, static_cast<float>(d));
        else
            store(dst, static_cast<double>(d));
        return true;
    }
    case Kind::CharPtr:
    {
        const char *s = nullptr;
        if (!lua_isnil(L, idx))
        {
            if (lua_type(L, idx) != LUA_TSTRING)
                return failed(err, "linkpy: expected a string or nil for a C char *, got %s",
                              luaL_typename(L, idx));
            s = lua_tostring(L, idx);
        }
        store(dst, s);
        return true;
    }
    // As the host bindings: the proxy's address. ptr_from_proxy throws.
    case Kind::Pointer:
        try
        {
            store(dst, linkpy::lua::ptr_from_proxy(L, idx));
            return true;
        }
        catch (const std::exception &e)
        {
            return failed(err, "%s", e.what());
        }
    case Kind::Struct: return struct_from_lua(L, idx, t, static_cast<char *>(dst), err);
    // Only a struct member: C passes and returns no arrays.
    case Kind::CharArray: return array_from_lua(L, idx, t, static_cast<char *>(dst), "?", err);
    default: return refused(t, "from Lua", err);
    }
}

} // namespace linkpy::uq::lua
