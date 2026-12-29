#include <stddef.h>
#include "linkpy.h"
struct chunk {
    enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind;
    union { struct { const unsigned char *data; linkpy_len len; } data; } u;
};
/* const: Python's own bytes, given back with linkpy_release. */
struct body {
    enum { BODY_ERROR, BODY_BYTES, BODY_ITER } kind;
    union {
        struct { const unsigned char *data; size_t len; } bytes;
        struct chunk (*next)(void);
    } u;
};
/* Not const: a copy, for free(). */
struct copy {
    enum { COPY_ERROR, COPY_BYTES } kind;
    union { struct { unsigned char *data; size_t len; } bytes; } u;
};
extern struct body body(int which);
extern struct copy copy(void);
extern unsigned long address(void);
extern int references(void);
extern int drop(void);
