/* A Lua callee with a function LinkPy cannot marshal, for a Python host. */
union Number { int i; float f; };
extern int good(int a);
extern int takes_union(union Number n);
