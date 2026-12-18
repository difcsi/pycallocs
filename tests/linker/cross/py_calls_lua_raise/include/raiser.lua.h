/* A Lua callee that raises: the error reaches the Python host as a
 * RuntimeError, and the module stays usable for the next call. */
extern int halve(int n);
