#include "foreign_library.h"

// A bytes with what self has now
static PyObject *real_bytes(DataProxyObject *self)
{
    PyObject *bytes = PyBytes_FromStringAndSize(NULL, self->len);
    if (bytes && self->len)
    {
        struct ss_access access;
        memcpy(PyBytes_AS_STRING(bytes), ss_begin_access(&access, self->p_base.p_ptr), self->len);
        ss_end_access(&access);
    }
    return bytes;
}

static PyObject *real_or_same(PyObject *obj)
{
    return Py_IS_TYPE(obj, &BytesProxy_Type) ? real_bytes((DataProxyObject *) obj) : Py_NewRef(obj);
}

static PyObject *bytes_getattr(DataProxyObject *self, PyObject *name)
{
    return DataProxy_GetAttr(self, name, real_bytes);
}

static Py_ssize_t bytes_length(DataProxyObject *self)
{
    return self->len;
}

// The object stays where it is from the first buffer on its allocation to the
// last: Alaska's pin does not count, so the allocation's one base proxy does.
SS_SCRUBBED(int, bytes_getbuffer, (DataProxyObject *self, Py_buffer *view, int flags), (self, view, flags))
{
    void *ptr = self->p_base.p_ptr;
    if (ss_is_handle(ptr))
    {
        if (!self->holder) self->holder = Proxy_GetOrCreateBase(ptr);
        if (!self->holder)
        {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_BufferError, "cannot keep the memory in place");
            view->obj = NULL;
            return -1;
        }
        ss_pin(ptr);
        ++self->holder->p_exports;
    }
    if (PyBuffer_FillInfo(view, (PyObject *) self, self->len ? ss_translate(ptr) : "", self->len, 0, flags) == 0)
        return 0;
    if (ss_is_handle(ptr) && !--self->holder->p_exports) ss_unpin(ptr);
    return -1;
}

static void bytes_releasebuffer(DataProxyObject *self, Py_buffer *view)
{
    if (ss_is_handle(self->p_base.p_ptr) && !--self->holder->p_exports) ss_unpin(self->p_base.p_ptr);
}

SS_SCRUBBED(Py_hash_t, bytes_hash, (DataProxyObject *self), (self))
{
    struct ss_access access;
    Py_hash_t hash = Py_HashBuffer(ss_begin_access(&access, self->p_base.p_ptr), self->len);
    ss_end_access(&access);
    return hash;
}

SS_SCRUBBED(PyObject *, bytes_compare, (PyObject *self, PyObject *other, int op), (self, other, op))
{
    if (!PyObject_CheckBuffer(other)) Py_RETURN_NOTIMPLEMENTED;
    PyObject *a = real_or_same(self), *b = real_or_same(other);
    PyObject *result = a && b ? PyObject_RichCompare(a, b, op) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

static PyObject *on_real(PyObject *(*f)(PyObject *, PyObject *), PyObject *a, PyObject *b)
{
    a = real_or_same(a);
    b = real_or_same(b);
    PyObject *result = a && b ? f(a, b) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

static PyObject *bytes_add(PyObject *a, PyObject *b) { return on_real(PySequence_Concat, a, b); }
static PyObject *bytes_multiply(PyObject *a, PyObject *b) { return on_real(PyNumber_Multiply, a, b); }

SS_SCRUBBED(PyObject *, bytes_item, (DataProxyObject *self, Py_ssize_t i), (self, i))
{
    if (i < 0 || (size_t) i >= self->len)
    {
        PyErr_SetString(PyExc_IndexError, "index out of range");
        return NULL;
    }
    struct ss_access access;
    unsigned char byte = ((unsigned char *) ss_begin_access(&access, self->p_base.p_ptr))[i];
    ss_end_access(&access);
    return PyLong_FromLong(byte);
}

SS_SCRUBBED(PyObject *, bytes_subscript, (DataProxyObject *self, PyObject *index), (self, index))
{
    if (PySlice_Check(index)) return on_real(PyObject_GetItem, (PyObject *) self, index);
    Py_ssize_t i = PyNumber_AsSsize_t(index, PyExc_IndexError);
    if (i == -1 && PyErr_Occurred()) return NULL;
    return bytes_item(self, i < 0 ? i + (Py_ssize_t) self->len : i);
}

// Through a memoryview, which checks values and sizes as Python does
static int bytes_ass_subscript(PyObject *self, PyObject *index, PyObject *value)
{
    if (!value)
    {
        PyErr_SetString(PyExc_TypeError, "the size of C's memory cannot change");
        return -1;
    }
    PyObject *view = PyMemoryView_FromObject(self);
    if (!view) return -1;
    int r = PyObject_SetItem(view, index, value);
    PyObject *released = NULL;
    if (r == 0) released = PyObject_CallMethod(view, "release", NULL);
    Py_XDECREF(released);
    Py_DECREF(view);
    return r;
}

static int bytes_contains(PyObject *self, PyObject *what)
{
    PyObject *bytes = real_or_same(self), *sub = real_or_same(what);
    int found = bytes && sub ? PySequence_Contains(bytes, sub) : -1;
    Py_XDECREF(bytes);
    Py_XDECREF(sub);
    return found;
}

static PyObject *bytes_repr(DataProxyObject *self)
{
    PyObject *bytes = real_bytes(self);
    PyObject *repr = bytes ? PyObject_Repr(bytes) : NULL;
    Py_XDECREF(bytes);
    return repr;
}

static PyObject *bytes_reduce(DataProxyObject *self, PyObject *protocol)
{
    return Py_BuildValue("O(N)", &PyBytes_Type, real_bytes(self));
}

static PyObject *bytes_class(PyObject *self, void *closure)
{
    return Py_NewRef(&PyBytes_Type);
}

static PyNumberMethods bytes_number = {
    .nb_add = bytes_add,
    .nb_multiply = bytes_multiply,
};

static PySequenceMethods bytes_sequence = {
    .sq_length = (lenfunc) bytes_length,
    .sq_item = (ssizeargfunc) bytes_item,
    .sq_contains = bytes_contains,
};

static PyMappingMethods bytes_mapping = {
    .mp_length = (lenfunc) bytes_length,
    .mp_subscript = (binaryfunc) bytes_subscript,
    .mp_ass_subscript = bytes_ass_subscript,
};

static PyBufferProcs bytes_buffer = {
    .bf_getbuffer = (getbufferproc) bytes_getbuffer,
    .bf_releasebuffer = (releasebufferproc) bytes_releasebuffer,
};

static PyMethodDef bytes_methods[] = {
    {"__reduce_ex__", (PyCFunction) bytes_reduce, METH_O, NULL},
    {NULL}
};

static PyGetSetDef bytes_getset[] = {
    {"__class__", bytes_class, NULL, NULL, NULL},
    {NULL}
};

PyTypeObject BytesProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.BytesProxy",
    .tp_doc = "Bytes in foreign memory; looks like a bytes, but can be written to",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(DataProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .tp_dealloc = (destructor) DataProxy_Dealloc,
    .tp_getattro = (getattrofunc) bytes_getattr,
    .tp_repr = (reprfunc) bytes_repr,
    .tp_hash = (hashfunc) bytes_hash,
    .tp_richcompare = bytes_compare,
    .tp_as_number = &bytes_number,
    .tp_as_sequence = &bytes_sequence,
    .tp_as_mapping = &bytes_mapping,
    .tp_as_buffer = &bytes_buffer,
    .tp_methods = bytes_methods,
    .tp_getset = bytes_getset,
};
