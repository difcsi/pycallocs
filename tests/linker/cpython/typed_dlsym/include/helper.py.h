#ifndef HELPER_PY_H
#define HELPER_PY_H
#include "linkpy_dlfcn.h"

typedef int one(int a);
typedef int two(int a, int b);
typedef linkpy_object make_two(int a, int b);
struct pair { int first; char name[4]; };
typedef struct pair swap(struct pair p);

/* helper.py, for what the test looks at from outside. */
extern int refs(void);
extern void replace_add(int with_other);
extern int is_add(linkpy_object object);
extern int is_number(linkpy_object object);

#endif
