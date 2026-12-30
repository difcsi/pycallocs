#ifndef LENT_H
#define LENT_H

#include "foreign_library.h"
#include <linkpy_proxies.h>

// A struct, a list or a dict that C lends (linkpy_proxies.h)
typedef struct {
    ProxyObject p_base;             // on the struct, or on the items; NULL if they could not be kept
    size_t len;                     // of the items
    void *address;                  // of the struct with the items' address and length; as it was lent
    const struct linkpy_shape *shape;
    const struct uniqtype *type;    // of the struct, or of an item
    PyObject *call;
    bool readonly;
    // Once the call has returned and Python still has the proxy:
    PyObject **kept;                // by item and slot, what each has; NULL for a number
    ProxyObject *holder;            // as in DataProxyObject
    // Of a dict (dict_proxy.c):
    PyObject *own;                  // the entries that Python added or replaced
    unsigned char *deleted;         // by item, 1 for each that Python deleted
    size_t changes;                 // how often an entry was added or deleted
} LentProxyObject;

extern PyTypeObject MembersProxy_Type;
extern PyTypeObject ListProxy_Type;
extern PyTypeObject DictProxy_Type;
extern PyTypeObject DictIter_Type;

void LentProxy_Dealloc(LentProxyObject *self);
int LentProxy_Traverse(LentProxyObject *self, visitproc visit, void *arg);
int LentProxy_Clear(LentProxyObject *self);
int LentProxy_IsGC(PyObject *self);
// What Python sees of a slot of the struct or item at p_ptr + offset
PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot);
// -1 with a TypeError if it is no number
int LentProxy_Write(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value);
// Borrowed, once the call has returned: what the slot has; NULL without an exception
// for a number, and with one if it could not be kept
PyObject *LentProxy_Kept(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot);

// Whether memory can stay where it is after the call: static, or held
bool Lent_CanStay(void *data);
bool Lent_IsStatic(void *data);

extern PyTypeObject LentCall_Type;

#endif
