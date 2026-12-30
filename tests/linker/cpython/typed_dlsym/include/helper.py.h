#ifndef HELPER_PY_H
#define HELPER_PY_H
#include "linkpy_dlfcn.h"

typedef int one(int a);
typedef int two(int a, int b);
typedef linkpy_object make_two(int a, int b);
typedef two *maker(int kind);
typedef maker *maker_maker(void);
struct outcome { enum { FAILED, NUMBER } kind; union { int number; } u; };
typedef struct outcome attempt(int a);
typedef attempt *make_attempt(int kind);
struct pair { int first; char name[4]; };
typedef struct pair swap(struct pair p);

/* helper.py, for what the test looks at from outside. */
extern int refs(void);
extern void replace_add(int with_other);
extern int is_add(linkpy_object object);
extern int closes(void);
extern int is_number(linkpy_object object);

#endif
