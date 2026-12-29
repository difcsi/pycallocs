#include <stddef.h>
struct value {
    enum { V_ERROR, V_BYTES, V_INT, V_FLOAT, V_BOOL, V_NONE } kind;
    union { struct { const unsigned char *data; size_t len; } bytes; int i; double d; _Bool b; } u;
};
typedef struct {
    enum { T_ERROR, T_BYTES } kind;
    union { struct { char *data; unsigned char len; } b; };
} tiny;
extern struct value get(int which);
extern tiny get_tiny(int which);
extern struct value gone(int which);
