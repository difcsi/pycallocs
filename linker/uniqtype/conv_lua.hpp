#pragma once
#include <string>
extern "C" {
#include <lua.h>
}
#include "uqcore.hpp"

// C values <-> Lua values, by the TypeInfo the core read from liballocs: the
// uniqtype mode's counterpart of the JIT path's lua_to / push_arg
// (lua/luacpputils.hpp), with the same mapping. Neither throws. Both may
// raise a Lua error (out of memory, a metamethod's), so they run inside a
// lua_pcall: nothing of theirs holds a C++ object across a Lua call.

namespace linkpy::uq::lua {

// Pushes the C value at src, or pushes nothing and returns false with what
// failed in err. An integer, a number, a boolean; a char * a string, NULL
// nil; another pointer a luaproxy proxy, NULL nil; a struct a table, one
// field per member; a char[N] a string of N bytes.
bool to_lua(lua_State *L, const TypeInfo &t, const void *src, std::string &err);
// The value at idx into the C value at dst (t.size bytes), or false with
// what failed in err; the stack is left as it was. An integer takes an
// integer, or a number truncated, and refuses one out of the C type's
// 64-bit range (or below 0 for an unsigned one narrower than 64 bits; a
// 64-bit one takes Lua's integer as its bits, as to_lua gives it). A
// boolean takes any value's truth. A char * is the string's own bytes, so
// only for an argument the value outlives (a host's call); nil is NULL. A
// pointer is a luaproxy proxy's address. A struct is read field by field
// from a table; a char * member is refused, as its string would not outlive
// the call. A char[N] member takes a string of at most N bytes.
bool from_lua(lua_State *L, int idx, const TypeInfo &t, void *dst, std::string &err);

} // namespace linkpy::uq::lua
