#include <luacpputils.hpp>

// The Lua sibling of template.cpp: the auditor prepends this file to the
// generated linkstub.cpp, so it brings luacpputils.hpp into scope for the
// trampolines and manages the linkstub's Lua VM. A constructor creates the
// shared lua_State when liblinkstub loads; a destructor closes it on unload.


#ifdef DEBUG
#include <iostream>
#endif

__attribute__((constructor)) void init_vms()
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

__attribute__((destructor)) void cleanup_vms()
{
    linkpy::lua::close_lua();
#ifdef DEBUG
    std::cout << "LuaVM Cleaned Up from linkstub" << std::endl;
#endif
}
