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
    // Once the call has returned and Python still has the proxy:
    PyObject *kept;                 // offset -> what the slot there has, but for numbers
    ProxyObject *holder;            // as in DataProxyObject
    bool copy;
} LentProxyObject;

extern PyTypeObject MembersProxy_Type;
extern PyTypeObject ListProxy_Type;
extern PyTypeObject DictProxy_Type;

void LentProxy_Dealloc(LentProxyObject *self);
int LentProxy_Traverse(LentProxyObject *self, visitproc visit, void *arg);
int LentProxy_Clear(LentProxyObject *self);
int LentProxy_IsGC(PyObject *self);
// What Python sees of a slot of the struct or item at p_ptr + offset
PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot);
// The same for a moment: the caller drops it while C still lends the memory
PyObject *LentProxy_Peek(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot);
// -1 with a TypeError if it is no number
int LentProxy_Write(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value);

// Whether memory can stay where it is after the call: static, or held
bool Lent_CanStay(void *data);
// Have it outlive the call where it is, or else a copy, which data is then
int Lent_Keep(void **data, size_t size, ProxyObject **holder, bool *copy);

extern PyTypeObject LentCall_Type;

#endif
