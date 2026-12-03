#include <luacpputils.hpp>
#include <mutex>

// The Lua sibling of template.cpp: the auditor prepends this file to the
// generated linkstub.cpp, so it brings luacpputils.hpp into scope for the
// trampolines and manages the linkstub's Lua VM. The state starts at the
// first call, not when the linkstub is loaded: a host may set LUA_PATH
// between loading the library and calling into it. A destructor closes it on
// unload.


#ifdef DEBUG
#include <iostream>
#endif

static std::once_flag linkpy_vm_once;

static void linkpy_start_vm()
{
    linkpy::lua::init_lua();
#ifdef LINKPY_INIT_LIB_DIR
    // Emitted by the auditor: the stub library's directory, searched for
    // modules after the defaults, so a language module's Lua half can live
    // beside its init library.
    linkpy::lua::add_module_dir(linkpy::lua::lua_state(), LINKPY_INIT_LIB_DIR);
#endif

#ifdef DEBUG
    std::cout << "LuaVM Initialized from linkstub" << std::endl;
#endif
}

// Threads that make their first call together all wait for the one start.
void linkpy::lua::ensure_vm()
{
    std::call_once(linkpy_vm_once, linkpy_start_vm);
}

__attribute__((destructor)) void cleanup_vms()
{
    linkpy::lua::close_lua();   // a no-op when no call started it
#ifdef DEBUG
    std::cout << "LuaVM Cleaned Up from linkstub" << std::endl;
#endif
}
