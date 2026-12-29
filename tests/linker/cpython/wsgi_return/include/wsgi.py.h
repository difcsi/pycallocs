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
extern struct unit_wsgi_response py_call(int req, struct unit_wsgi_meta meta);
extern int ticks(void);
