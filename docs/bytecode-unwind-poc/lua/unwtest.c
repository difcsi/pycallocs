/* Test module for the Lua side of bytecode-keyed unwinding: a C function
 * that reaches c_function() through the VM's native-call transition. */
#include <stdio.h>
#include <stdlib.h>
#include "lua.h"
#include "lauxlib.h"

void lua_callnative(lua_State *L, void (*thunk)(void *), void *env);

__attribute__((noinline)) void c_function(void)
{
    __asm__("");
}

static void thunk(void *env) { (void)env; c_function(); }

static int call_native(lua_State *L)
{
    lua_callnative(L, thunk, NULL);
    return 0;
}

int luaopen_unwtest(lua_State *L)
{
    lua_pushcfunction(L, call_native);
    return 1;
}
