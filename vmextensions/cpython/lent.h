#ifndef LENT_H
#define LENT_H

#include "foreign_library.h"
#include <linkpy_proxies.h>

// A struct, a list or a dict that C lends (linkpy_proxies.h)
typedef struct {
    ProxyObject p_base;             // on the struct, or on the items
    size_t len;                     // of the items
    const struct linkpy_shape *shape;
    const struct uniqtype *type;    // of the struct, or of an item
    PyObject *call;
    PyObject *own;                  // of a dict: a real one with its items, once Python went over it
    bool changed;                   // Python may have changed own, which then counts and not the items
} LentProxyObject;

extern PyTypeObject MembersProxy_Type;
extern PyTypeObject ListProxy_Type;
extern PyTypeObject DictProxy_Type;

PyObject *LentProxy_New(PyTypeObject *type, void *data, size_t len, const struct linkpy_shape *shape,
    const struct uniqtype *uniqtype, PyObject *call);
void LentProxy_Dealloc(LentProxyObject *self);
// What Python sees of a slot of the struct or item at p_ptr + offset
PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot);
// -1 with a TypeError if it is no number
int LentProxy_Write(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value);

#endif
