#ifndef SERVER_PY_H
#define SERVER_PY_H
#include "linkpy_dlfcn.h"

/* server.py, for what the test looks at from outside. */
extern int refs(void);
extern void replace_f(int with_other);

#endif
