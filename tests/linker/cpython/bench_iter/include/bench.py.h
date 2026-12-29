#include <stddef.h>
#include "linkpy.h"
#define CAPACITY 65536
struct chunk {
    enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind;
    union { struct { unsigned char *data; size_t len; } data; } u;
};
struct stream {
    enum { STREAM_ERROR, STREAM_ITER } kind;
    union { struct chunk (*next)(void); } u;
};
struct fixed { unsigned char data[CAPACITY]; int len; };
extern struct stream open_stream(int size);
extern struct fixed next_fixed(int size);
