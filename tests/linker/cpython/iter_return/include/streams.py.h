#include <stddef.h>
#include "linkpy.h"
struct chunk {
    enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind;
    union { struct { unsigned char *data; size_t len; } data; } u;
};
typedef struct chunk (*next_fn)(void);
struct stream {
    enum { STREAM_ERROR, STREAM_BYTES, STREAM_ITER } kind;
    union { struct { unsigned char *data; size_t len; } body; next_fn next; } u;
};
struct op {
    enum { OP_ERROR, OP_FN } kind;
    union { int (*fn)(int a, int b); } u;
};
struct number {
    enum { N_ERROR, N_VALUE } kind;
    union { double value; } u;
};
struct half {
    enum { HALF_ERROR, HALF_FN } kind;
    union { struct number (*fn)(short a, double b); } u;
};
enum colour { RED = -1, BLUE = 5 };
struct painter {
    enum { P_ERROR, P_FN } kind;
    union { enum colour (*fn)(enum colour c, enum colour *unused); } u;
};
extern struct painter get_painter(int which);
extern struct stream open_stream(int which);
extern struct op get_op(int which);
extern struct half get_half(int which);
extern int closed(int which);
extern int refs(void);
