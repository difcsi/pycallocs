/* A module that lives next to the init library (where an installed language
 * module keeps its Lua half) is found without any LUA_PATH: the stub
 * library's directory is on the module search path, as on the Python side. */
extern int value_beside();
