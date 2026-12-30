#ifndef HELPER_PY_H
#define HELPER_PY_H

#include "linkpy_dlfcn.h"

struct request { linkpy_str _0; int _1; };
struct reply {
    enum { REPLY_ERROR, REPLY_DATA } kind;
    union { struct { unsigned char *data; size_t len; } data; } u;
};
struct Point { int x; double y; };

typedef struct reply handler(struct request r, int times);
typedef handler *factory(int times);
typedef int two(int a, int b);
typedef struct Point move(struct Point p, int by);

extern int started(void);

#endif
