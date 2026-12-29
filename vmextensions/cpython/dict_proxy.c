#include "lent.h"

// A lent dict: an array of keys and values in C, where lookups go. When Python goes
// over the dict it gets a real one, of proxies, whose rules are then those of dict.
// Changes are made there, never in the array, and lookups go there after the first.

static PyObject *read_item(LentProxyObject *self, size_t i, int which)
{
    const struct linkpy_slot *slot = &self->shape->slots[which];
    return LentProxy_Read(self, i * self->shape->item_size + slot->offset, slot);
}

// Borrowed
static PyObject *own_dict(LentProxyObject *self)
{
    if (self->own) return self->own;
    PyObject *own = PyDict_New();
    for (size_t i = 0; own && i < self->len; ++i)
    {
        PyObject *key = read_item(self, i, 0);
        PyObject *value = key ? read_item(self, i, 1) : NULL;
        if (!value || PyDict_SetItem(own, key, value) < 0) Py_CLEAR(own);
        Py_XDECREF(key);
        Py_XDECREF(value);
    }
    if (self->own) Py_XSETREF(own, NULL); // made meanwhile, by a key's or value's own code
    else self->own = own;
    return self->own;
}

// The last item with this text as its key, or the number of items
static size_t find_text(LentProxyObject *self, PyObject *key)
{
    const struct linkpy_slot *slot = &self->shape->slots[0];
    size_t i = self->len, len;
    while (i-- > 0)
    {
        char *address = (char *) self->p_base.p_ptr + i * self->shape->item_size + slot->offset;
        struct ss_access access;
        char *raw = ss_begin_access(&access, address);
        void *data;
        memcpy(&data, raw + slot->shape->data, sizeof data);
        memcpy(&len, raw + slot->shape->len, sizeof len);
        ss_end_access(&access);
        if (Text_Equal(data, len, key)) return i;
    }
    return self->len;
}

// The last item with this key. 1, 0, or -1 with an exception.
static int find(LentProxyObject *self, PyObject *key, size_t *found)
{
    const bool text = PyUnicode_Check(key) || Py_IS_TYPE(key, &TextProxy_Type);
    if (!text && PyObject_Hash(key) == -1) return -1;
    const struct linkpy_slot *slot = &self->shape->slots[0];
    if (slot->shape && slot->shape->kind == LINKPY_TEXT && !slot->pointer && !self->kept)
    {
        *found = text ? find_text(self, key) : self->len;
        return *found < self->len;
    }
    for (size_t i = self->len; i-- > 0; )
    {
        PyObject *other = LentProxy_Peek(self, i * self->shape->item_size + slot->offset, slot);
        int same = other ? PyObject_RichCompareBool(other, key, Py_EQ) : -1;
        Py_XDECREF(other);
        *found = i;
        if (same) return same;
    }
    return 0;
}

// A new reference in value if there is one; else as find
static int get(LentProxyObject *self, PyObject *key, PyObject **value)
{
    *value = NULL;
    if (self->changed) return PyDict_GetItemRef(self->own, key, value);
    size_t i;
    int found = find(self, key, &i);
    if (found == 1 && !(*value = read_item(self, i, 1))) return -1;
    return found;
}

static PyObject *dict_subscript(LentProxyObject *self, PyObject *key)
{
    PyObject *value;
    if (get(self, key, &value) == 0) PyErr_SetObject(PyExc_KeyError, key);
    return value;
}

static PyObject *dict_get(LentProxyObject *self, PyObject *const *args, Py_ssize_t nargs)
{
    PyObject *value;
    if (nargs < 1 || nargs > 2)
    {
        PyErr_Format(PyExc_TypeError, "get expected 1 or 2 arguments, got %zd", nargs);
        return NULL;
    }
    if (get(self, args[0], &value) == 0) return Py_NewRef(nargs > 1 ? args[1] : Py_None);
    return value;
}

static int dict_contains(LentProxyObject *self, PyObject *key)
{
    size_t i;
    return self->changed ? PyDict_Contains(self->own, key) : find(self, key, &i);
}

static int dict_ass_subscript(LentProxyObject *self, PyObject *key, PyObject *value)
{
    PyObject *own = own_dict(self);
    if (!own) return -1;
    self->changed = true;
    return value ? PyDict_SetItem(own, key, value) : PyDict_DelItem(own, key);
}

static Py_ssize_t dict_length(LentProxyObject *self)
{
    PyObject *own = own_dict(self);
    return own ? PyDict_Size(own) : -1;
}

static int dict_bool(LentProxyObject *self)
{
    return self->changed ? PyDict_Size(self->own) != 0 : self->len != 0;
}

static PyObject *dict_iter(LentProxyObject *self)
{
    PyObject *own = own_dict(self);
    return own ? PyObject_GetIter(own) : NULL;
}

static PyObject *dict_repr(LentProxyObject *self)
{
    PyObject *own = own_dict(self);
    return own ? PyObject_Repr(own) : NULL;
}

// Methods that are not here are those of the real dict, and may change it, as may
// what they return
static PyObject *dict_getattr(LentProxyObject *self, PyObject *name)
{
    PyObject *attr = PyObject_GenericGetAttr((PyObject *) self, name);
    if (attr || !PyErr_ExceptionMatches(PyExc_AttributeError)
            || (PyUnicode_GET_LENGTH(name) > 1 && PyUnicode_READ_CHAR(name, 0) == '_'))
        return attr;
    PyErr_Clear();
    PyObject *own = own_dict(self);
    PyObject *method = own ? PyObject_GetAttr(own, name) : NULL;
    if (method) self->changed = true;
    return method;
}

// Borrowed: obj, or the real dict of a dict proxy
static PyObject *real(PyObject *obj)
{
    return Py_IS_TYPE(obj, &DictProxy_Type) ? own_dict((LentProxyObject *) obj) : obj;
}

static PyObject *dict_compare(PyObject *self, PyObject *other, int op)
{
    if (!PyDict_Check(other) && !Py_IS_TYPE(other, &DictProxy_Type)) Py_RETURN_NOTIMPLEMENTED;
    PyObject *a = real(self), *b = real(other);
    return a && b ? PyObject_RichCompare(a, b, op) : NULL;
}

static PyObject *dict_or(PyObject *a, PyObject *b)
{
    a = real(a);
    b = real(b);
    return a && b ? PyNumber_Or(a, b) : NULL;
}

static PyObject *dict_inplace_or(PyObject *self, PyObject *other)
{
    PyObject *own = real(self), *b = real(other);
    if (own) ((LentProxyObject *) self)->changed = true;
    PyObject *result = own && b ? PyNumber_InPlaceOr(own, b) : NULL;
    if (!result) return NULL;
    Py_DECREF(result);
    return Py_NewRef(self);
}

static PyObject *dict_reversed(LentProxyObject *self, PyObject *noargs)
{
    PyObject *own = own_dict(self);
    return own ? PyObject_CallMethod(own, "__reversed__", NULL) : NULL;
}

static PyObject *dict_reduce(LentProxyObject *self, PyObject *protocol)
{
    PyObject *own = own_dict(self);
    return own ? Py_BuildValue("O(N)", &PyDict_Type, PyDict_Copy(own)) : NULL;
}

static PyObject *dict_class(PyObject *self, void *closure)
{
    return Py_NewRef(&PyDict_Type);
}

static PyNumberMethods dict_number = {
    .nb_bool = (inquiry) dict_bool,
    .nb_or = dict_or,
    .nb_inplace_or = dict_inplace_or,
};

static PySequenceMethods dict_sequence = {
    .sq_contains = (objobjproc) dict_contains,
};

static PyMappingMethods dict_mapping = {
    .mp_length = (lenfunc) dict_length,
    .mp_subscript = (binaryfunc) dict_subscript,
    .mp_ass_subscript = (objobjargproc) dict_ass_subscript,
};

static PyMethodDef dict_methods[] = {
    {"get", (PyCFunction)(void (*)(void)) dict_get, METH_FASTCALL, NULL},
    {"__reversed__", (PyCFunction) dict_reversed, METH_NOARGS, NULL},
    {"__reduce_ex__", (PyCFunction) dict_reduce, METH_O, NULL},
    {NULL}
};

static PyGetSetDef dict_getset[] = {
    {"__class__", dict_class, NULL, NULL, NULL},
    {NULL}
};

PyTypeObject DictProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.DictProxy",
    .tp_doc = "Keys and values that C lends; looks like a dict",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(LentProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_MAPPING,
    .tp_dealloc = (destructor) LentProxy_Dealloc,
    .tp_traverse = (traverseproc) LentProxy_Traverse,
    .tp_clear = (inquiry) LentProxy_Clear,
    .tp_is_gc = LentProxy_IsGC,
    .tp_free = PyObject_GC_Del,
    .tp_getattro = (getattrofunc) dict_getattr,
    .tp_repr = (reprfunc) dict_repr,
    .tp_hash = PyObject_HashNotImplemented,
    .tp_richcompare = dict_compare,
    .tp_iter = (getiterfunc) dict_iter,
    .tp_as_number = &dict_number,
    .tp_as_sequence = &dict_sequence,
    .tp_as_mapping = &dict_mapping,
    .tp_methods = dict_methods,
    .tp_getset = dict_getset,
};
