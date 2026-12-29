#include <stddef.h>
#include "linkpy.h"
struct wsgi_str     { const linkpy_latin1 *data; size_t len; };
struct wsgi_header  { struct wsgi_str name; struct wsgi_str value; };
struct wsgi_headers { const struct wsgi_header *items; size_t len; };
struct wsgi_bytes   { const unsigned char *data; size_t len; };
struct wsgi_write { void (*fn)(void *self, struct wsgi_bytes data); void *self; };
struct wsgi_start_response {
    struct wsgi_write (*fn)(void *self, struct wsgi_str status, struct wsgi_headers headers, linkpy_object exc_info);
    void *self;
};

enum color { RED, BLUE };
struct point { int x; double y; };
struct every {
    int (*fn)(void *self, int i, unsigned char small, double d, _Bool b, const char *s,
              struct wsgi_bytes bytes, struct wsgi_str latin, struct wsgi_headers headers,
              struct point p, linkpy_object last);
    void *self;
};
struct tiny_bytes { const unsigned char *data; unsigned char len; };
struct more { enum color (*fn)(void *self, enum color c, float f, struct tiny_bytes bytes); void *self; };
struct results { struct point (*fn)(void *self, int which); void *self; };
struct texts { const char *(*fn)(void *self, int which); void *self; };
struct node;
struct nodes { const struct node *items; int len; };
struct node { int value; struct nodes children; };
struct tree { long (*fn)(void *self, struct node node); void *self; };

extern int run(int which, struct every every, struct more more, struct tree tree, struct results results, struct texts texts,
               struct wsgi_start_response start);
extern int later(int which);
