#pragma once
#include <vector>
#include "linkcheck.hpp"

// The auditor's link-time check for a Lua callee: does every stub's module
// load, and define the function, as the linkstub would find it
// (push_module_function)? It runs in the auditor, in a state of its own
// (new_state) closed afterwards: Lua is small and keeps nothing process-wide.
// LUA_PATH and LUA_CPATH come from the start-up snapshot (linkpy_getenv). The
// modules' own output is discarded. A passing check is recorded in the check
// cache (linkstub_cache.hpp): a start whose record still holds loads no
// module. Throws nothing.
namespace linkpy::lua {

// Marks the entries found (is_loaded, source_file/source_line).
check::CheckReport check_functions(std::vector<FunLinkEntry> &linkmap);

} // namespace linkpy::lua
