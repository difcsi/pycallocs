#include <stddef.h>
#include <sys/types.h>
#include "linkpy.h"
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

struct wsgi_data  { unsigned char *data; size_t len; };
struct wsgi_lines { struct wsgi_data *items; size_t len; };
struct wsgi_line {
    enum { LINE_ERROR, LINE_DATA, LINE_END } kind;
    union { struct wsgi_data data; } u;
};
struct wsgi_input {
    struct wsgi_data  (*read)(void *self, const ssize_t *size);
    struct wsgi_data  (*readline)(void *self, const ssize_t *size);
    struct wsgi_lines (*readlines)(void *self, linkpy_object hint);
    struct wsgi_line  (*next)(void *self);
    void *self;
};
struct environ_value {
    enum { VALUE_ERROR, VALUE_STR, VALUE_INPUT } kind;
    union { struct wsgi_str str; struct wsgi_input input; } u;
};
struct environ_item { struct wsgi_str key; struct environ_value value; };
struct wsgi_environ { const struct environ_item *items; linkpy_dict_len len; };

extern struct unit_wsgi_response py_call(int target, struct wsgi_environ environ,
                                         struct wsgi_start_response start_response);
extern int start_late(void);
extern int ticks(void);
