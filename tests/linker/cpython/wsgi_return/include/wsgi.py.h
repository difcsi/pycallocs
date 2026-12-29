#include <stddef.h>
#include "linkpy.h"
struct unit_wsgi_meta { const char *method; const char *path; };
struct unit_wsgi_chunk {
    enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind;
    union {
        struct { unsigned char *data; size_t len; } data;
    } u;
};
typedef struct unit_wsgi_chunk (*unit_wsgi_next)(void);

struct unit_wsgi_response {
    enum { WSGI_ERROR, WSGI_BYTES, WSGI_ITER } kind;
    union {
        struct { unsigned char *data; size_t len; } body;
        unit_wsgi_next next;
    } u;
};

struct wsgi_str     { const linkpy_latin1 *data; size_t len; };
struct wsgi_header  { struct wsgi_str name; struct wsgi_str value; };
struct wsgi_headers { const struct wsgi_header *items; size_t len; };
struct wsgi_bytes   { const unsigned char *data; size_t len; };
struct wsgi_write {
    void (*fn)(void *self, struct wsgi_bytes data);
    void *self;
};
struct wsgi_start_response {
    struct wsgi_write (*fn)(void *self, struct wsgi_str status, struct wsgi_headers headers, linkpy_object exc_info);
    void *self;
};
extern struct unit_wsgi_response py_call(int req, struct unit_wsgi_meta meta,
                                         struct wsgi_start_response start_response);
extern int start_late(void);
extern int ticks(void);
