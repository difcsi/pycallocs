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

/* TEXT is Latin-1; in UTF8 what is none is U+FFFD. */
enum linkpy_kind { LINKPY_MEMBERS, LINKPY_TEXT, LINKPY_BYTES, LINKPY_LIST, LINKPY_DICT, LINKPY_VALUE, LINKPY_UTF8 };

/* READONLY: C has it as const. Of a slot with POINTER, what it points to; of a shape, what
 * data points to; else the memory itself, with the structs in it. */
enum { LINKPY_POINTER = 1, LINKPY_READONLY = 2 };

/* Of data_of. MOVES: C's memory that cannot stay after the call, and is copied then.
 * With IS_UTF8 for a text proxy that is UTF8. */
enum { LINKPY_NO_DATA, LINKPY_STAYS, LINKPY_MOVES, LINKPY_IS_UTF8 = 4 };

struct linkpy_shape;
struct linkpy_slot {                    /* a member, an item, a key or a value */
    const char *name;                   /* NULL but for members */
    size_t offset;
    int flags;                          /* LINKPY_POINTER: it has the address of the struct, or NULL, which is None */
    const struct linkpy_shape *shape;   /* NULL: a number, read as pycallocs reads the type */
};
struct linkpy_shape {                   /* static data */
    const char *type;                   /* the struct's name; NULL for a VALUE, and for two members of another struct
                                         * that are text, bytes or a list of items with shapes */
    size_t size;
    enum linkpy_kind kind;
    int flags;
    size_t data, len;                   /* offsets of the pointer and of its length */
    int len_size;                       /* of that integer, negative if it is signed; 0 for a size_t */
    size_t item_size;
    const struct linkpy_slot *slots;    /* the members; or the item; or the key and the value */
    size_t slot_count;
    PyObject *(*value)(void *address, int flags, PyObject *call);   /* LINKPY_VALUE: converted by LinkPy, which may lend parts
                                                                     * of it, and copies what an object of its own needs later */
};

#define LINKPY_PROXIES_VERSION 3

struct linkpy_proxies {
    int version;
    PyObject *(*begin)(void);           /* a call that lends */
    /* It has returned. Leaves a pending exception as it is. What Python has that cannot
     * outlive the call raises ReferenceError from now on. */
    void (*end)(PyObject *call);
    PyObject *(*lend)(void *address, const struct linkpy_shape *shape, int flags, PyObject *call);
    PyObject *(*lend_data)(void *data, size_t len, enum linkpy_kind kind, int flags, PyObject *call);   /* TEXT, BYTES or UTF8 */
    PyObject *(*adopt)(void *block, ptrdiff_t len);                 /* a body that C gives away; -1: the block's size */
    PyObject *(*hold)(void *block);     /* an object that keeps a block of the heap; C calls free() when it is done with it */
    int (*data_of)(PyObject *object, void **data, size_t *len);     /* of a text or body proxy; NO_DATA for any other object */
};

#ifdef __cplusplus
}
#endif

#endif
