#pragma once
#include <string>
#include <utility>
#include <vector>
#include "uqcore.hpp"

// What a host module (host_py.cpp, host_lua.cpp) does with a uniqtype-mode
// stub library before it makes its own language's modules: open it, refuse
// one of its own language, bind it, and take its functions, checked for a
// cross-language call. The registry, the host token and the error are the
// callee runtime's, so they are reached through the library's handle; the
// core a host links is for cross_reject only, and its own copies of them are
// never used. Throws std::bad_alloc only.

namespace linkpy::uq::host {

// The callee runtime's C ABI (uqcore.hpp), as the library's handle finds it.
struct Abi
{
    size_t (*functions_copy)(Function **, size_t);
    void (*host_enter)();
    void (*host_leave)();
    int (*take_error)(char *, size_t);
    int (*bind_pending_for)(void *, char *, size_t);
};

// Each module's name and functions, in the order hostgen gives them.
using Modules = std::vector<std::pair<std::string, std::vector<Function *>>>;

enum class Opened { Library, NotUniqtype, NotLoaded, Refused };

// Opens the library at path for a host of language lang ("python", "lua"),
// whose name in texts is Lang ("Python", "Lua"). It is RTLD_LOCAL until it is
// accepted: a refused library's runtime, one of the host's own language
// above all, must not export its symbols over the host's. Never closed: the
// closures and their Functions are the process's. Library: it is global and
// bound, abi and mods filled. NotUniqtype: it does not define
// linkpy_uniqtype_mode. NotLoaded: dlopen failed, text says why, and a later
// open may succeed, so it is no refusal to keep. Refused: text is why, every line "linkpy: ...", and a
// call from C into the library fails too (its bind's failure, or
// linkpy_uq_refuse).
Opened open(const char *path, const char *lang, const char *Lang, Abi &abi, Modules &mods,
            std::string &text);

} // namespace linkpy::uq::host
