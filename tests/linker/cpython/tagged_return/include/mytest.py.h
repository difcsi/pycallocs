#include <stddef.h>
struct value {
    enum { V_ERROR, V_BYTES, V_INT, V_FLOAT, V_BOOL, V_NONE } kind;
    union { struct { unsigned char *data; size_t len; } bytes; int i; double d; _Bool b; } u;
};
typedef struct {
    enum { T_ERROR, T_BYTES } kind;
    union { struct { char *data; unsigned char len; } b; };
} tiny;
/* A one-byte tag, and enumerators that are C++ or Python.h names. */
struct narrow {
    enum __attribute__((packed)) { CO_VARARGS, class, new } kind;
    union { unsigned char c; float f; } u;
};
/* Python's own bytes. */
struct own {
    enum { O_ERROR, O_BYTES } kind;
    union { struct { const unsigned char *data; size_t len; } bytes; } u;
};
extern struct own get_own(void);
extern unsigned long own_address(void);
extern struct narrow get_narrow(int which);
extern struct value get(int which);
extern tiny get_tiny(int which);
extern struct value gone(int which);
