#ifndef LINKPY_PROXIES_H
#define LINKPY_PROXIES_H

/* What LinkPy uses of pycallocs, the capsule allocs._linkpy: proxies on memory that C
 * lends for a call or gives away. LinkPy says what a struct is to Python, its shape;
 * pycallocs knows no declaration. Addresses may be Alaska handles. */
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _object PyObject;

enum linkpy_kind { LINKPY_MEMBERS, LINKPY_TEXT, LINKPY_BYTES, LINKPY_LIST, LINKPY_DICT, LINKPY_VALUE };

struct linkpy_shape;
struct linkpy_slot {                    /* a member, an item, a key or a value */
    const char *name;                   /* NULL but for members */
    size_t offset;
    int pointer;                        /* it has the address of the struct, or NULL, which is None */
    const struct linkpy_shape *shape;   /* NULL: a number, read as pycallocs reads the type */
};
struct linkpy_shape {                   /* static data */
    const char *type;                   /* the struct's name; NULL for text and bytes that are two members of another struct */
    size_t size;
    enum linkpy_kind kind;
    size_t data, len;                   /* offsets of the pointer and of its size_t length */
    size_t item_size;
    const struct linkpy_slot *slots;    /* the members; or the item; or the key and the value */
    size_t slot_count;
    PyObject *(*value)(void *address, PyObject *call);   /* LINKPY_VALUE: converted by LinkPy, which may lend parts of it */
};

#define LINKPY_PROXIES_VERSION 1

struct linkpy_proxies {
    int version;
    PyObject *(*begin)(void);           /* a call that lends */
    int (*end)(PyObject *call);         /* it has returned */
    PyObject *(*lend)(void *address, const struct linkpy_shape *shape, PyObject *call);
    PyObject *(*lend_data)(void *data, size_t len, enum linkpy_kind kind, PyObject *call);   /* text or bytes */
    PyObject *(*adopt)(void *block, ptrdiff_t len);                 /* a body that C gives away; -1: the block's size */
    int (*data_of)(PyObject *object, void **data, size_t *len);     /* 1 for a text or body proxy; 0 for any other object */
};

#ifdef __cplusplus
}
#endif

#endif
