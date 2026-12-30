#include "lent.h"

// Lent structs, with members by attribute and in brackets, and lent lists

static const struct linkpy_slot *find_slot(LentProxyObject *self, PyObject *name)
{
    for (size_t i = 0; i < self->shape->slot_count; ++i)
        if (PyUnicode_EqualToUTF8(name, self->shape->slots[i].name)) return &self->shape->slots[i];
    return NULL;
}

static PyObject *members_getattr(LentProxyObject *self, PyObject *name)
{
    const struct linkpy_slot *slot = find_slot(self, name);
    return slot ? LentProxy_Read(self, slot->offset, slot) : PyObject_GenericGetAttr((PyObject *) self, name);
}

static int members_setattr(LentProxyObject *self, PyObject *name, PyObject *value)
{
    const struct linkpy_slot *slot = find_slot(self, name);
    if (slot && value) return LentProxy_Write(self, slot->offset, slot, value);
    PyErr_Format(PyExc_AttributeError, slot ? "member '%U' of 'struct %s' cannot be deleted"
        : "no member '%U' in 'struct %s'", name, self->shape->type);
    return -1;
}

static const struct linkpy_slot *slot_of_key(LentProxyObject *self, PyObject *key)
{
    if (!PyUnicode_Check(key))
    {
        PyErr_Format(PyExc_TypeError, "a struct's members are found by name, not by %s", Py_TYPE(key)->tp_name);
        return NULL;
    }
    const struct linkpy_slot *slot = find_slot(self, key);
    if (!slot) PyErr_SetObject(PyExc_KeyError, key);
    return slot;
}

static PyObject *members_subscript(LentProxyObject *self, PyObject *key)
{
    const struct linkpy_slot *slot = slot_of_key(self, key);
    return slot ? LentProxy_Read(self, slot->offset, slot) : NULL;
}

static int members_ass_subscript(LentProxyObject *self, PyObject *key, PyObject *value)
{
    const struct linkpy_slot *slot = slot_of_key(self, key);
    if (!slot) return -1;
    if (value) return LentProxy_Write(self, slot->offset, slot, value);
    PyErr_Format(PyExc_TypeError, "member '%U' cannot be deleted", key);
    return -1;
}

static PyObject *members_repr(LentProxyObject *self)
{
    // As for other structs: one inside another of its type is not printed again
    PyObject *type = (PyObject *) ForeignType_GetOrCreate(self->type);
    if (!type) return NULL;
    PyObject *repr = NULL, *parts = NULL, *separator = NULL;
    int entered = Py_ReprEnter(type);
    if (entered > 0) repr = PyUnicode_FromFormat("(%s){...}", self->shape->type);
    if (entered != 0)
    {
        Py_DECREF(type);
        return repr;
    }
    parts = PyList_New(0);
    for (size_t i = 0; parts && i < self->shape->slot_count; ++i)
    {
        const struct linkpy_slot *slot = &self->shape->slots[i];
        PyObject *value = LentProxy_Read(self, slot->offset, slot);
        PyObject *part = value ? PyUnicode_FromFormat("%s: %R", slot->name, value) : NULL;
        if (!part || PyList_Append(parts, part) < 0) Py_CLEAR(parts);
        Py_XDECREF(part);
        Py_XDECREF(value);
    }
    separator = parts ? PyUnicode_FromString(", ") : NULL;
    PyObject *text = separator ? PyUnicode_Join(separator, parts) : NULL;
    if (text) repr = PyUnicode_FromFormat("(%s){%U}", self->shape->type, text);
    Py_XDECREF(text);
    Py_XDECREF(separator);
    Py_XDECREF(parts);
    Py_ReprLeave(type);
    Py_DECREF(type);
    return repr;
}

static PyMappingMethods members_mapping = {
    .mp_subscript = (binaryfunc) members_subscript,
    .mp_ass_subscript = (objobjargproc) members_ass_subscript,
};

PyTypeObject MembersProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.MembersProxy",
    .tp_doc = "A struct that C lends",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(LentProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_HAVE_GC,
    .tp_dealloc = (destructor) LentProxy_Dealloc,
    .tp_traverse = (traverseproc) LentProxy_Traverse,
    .tp_clear = (inquiry) LentProxy_Clear,
    .tp_is_gc = LentProxy_IsGC,
    .tp_free = PyObject_GC_Del,
    .tp_getattro = (getattrofunc) members_getattr,
    .tp_setattro = (setattrofunc) members_setattr,
    .tp_repr = (reprfunc) members_repr,
    .tp_as_mapping = &members_mapping,
};

static Py_ssize_t list_length(LentProxyObject *self)
{
    return self->len;
}

static PyObject *list_item(LentProxyObject *self, Py_ssize_t i)
{
    if (i < 0 || (size_t) i >= self->len)
    {
        PyErr_SetString(PyExc_IndexError, "list index out of range");
        return NULL;
    }
    const struct linkpy_slot *slot = self->shape->slots;
    return LentProxy_Read(self, i * self->shape->item_size + slot->offset, slot);
}

static int list_ass_item(LentProxyObject *self, Py_ssize_t i, PyObject *value)
{
    if (i < 0 || (size_t) i >= self->len || !value)
    {
        PyErr_SetString(value ? PyExc_IndexError : PyExc_TypeError,
            value ? "list assignment index out of range" : "the size of C's memory cannot change");
        return -1;
    }
    const struct linkpy_slot *slot = self->shape->slots;
    return LentProxy_Write(self, i * self->shape->item_size + slot->offset, slot, value);
}

static PyObject *list_subscript(LentProxyObject *self, PyObject *index)
{
    if (PySlice_Check(index))
    {
        PyObject *list = PySequence_List((PyObject *) self);
        PyObject *slice = list ? PyObject_GetItem(list, index) : NULL;
        Py_XDECREF(list);
        return slice;
    }
    if (!PyIndex_Check(index))
    {
        PyErr_Format(PyExc_TypeError, "list indices must be integers or slices, not %s", Py_TYPE(index)->tp_name);
        return NULL;
    }
    Py_ssize_t i = PyNumber_AsSsize_t(index, PyExc_IndexError);
    if (i == -1 && PyErr_Occurred()) return NULL;
    return list_item(self, i < 0 ? i + (Py_ssize_t) self->len : i);
}

static PyObject *list_compare(PyObject *self, PyObject *other, int op)
{
    if (!PyList_Check(other) && !Py_IS_TYPE(other, &ListProxy_Type)) Py_RETURN_NOTIMPLEMENTED;
    PyObject *a = PySequence_List(self), *b = PySequence_List(other);
    PyObject *result = a && b ? PyObject_RichCompare(a, b, op) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

static PyObject *list_repr(PyObject *self)
{
    PyObject *list = PySequence_List(self);
    PyObject *repr = list ? PyObject_Repr(list) : NULL;
    Py_XDECREF(list);
    return repr;
}

static PySequenceMethods list_sequence = {
    .sq_length = (lenfunc) list_length,
    .sq_item = (ssizeargfunc) list_item,
    .sq_ass_item = (ssizeobjargproc) list_ass_item,
};

static PyMappingMethods list_mapping = {
    .mp_length = (lenfunc) list_length,
    .mp_subscript = (binaryfunc) list_subscript,
};

PyTypeObject ListProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.ListProxy",
    .tp_doc = "A list that C lends",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(LentProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_SEQUENCE,
    .tp_dealloc = (destructor) LentProxy_Dealloc,
    .tp_traverse = (traverseproc) LentProxy_Traverse,
    .tp_clear = (inquiry) LentProxy_Clear,
    .tp_is_gc = LentProxy_IsGC,
    .tp_free = PyObject_GC_Del,
    .tp_repr = list_repr,
    .tp_hash = PyObject_HashNotImplemented,
    .tp_richcompare = list_compare,
    .tp_as_sequence = &list_sequence,
    .tp_as_mapping = &list_mapping,
};
