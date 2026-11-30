// What every linkstub.cpp with a Lua side includes that is the same for every
// stub: Lua's headers, the standard library, the marshaller's templates.
// linker/linkstub.cmake precompiles it (alone for a Lua callee, after
// cpython/linkstub_pch.hpp for a cross-language stub) with the JIT compile's
// own flags, and the build command pre-includes it (-include). Anything added
// to template_lua.cpp / template_host_lua.cpp's includes belongs here too; a
// header missing here is still parsed, only not ahead of time.
#include <cstdio>
#include <stdexcept>
#include <string>
#include <luacpputils.hpp>
