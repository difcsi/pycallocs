#include "lent.h"

PyObject *DataProxy_New(PyTypeObject *type, void *data, size_t len, bool readonly)
{
    DataProxyObject *obj = PyObject_New(DataProxyObject, type);
    if (!obj) return NULL;
    obj->p_base.p_ptr = data;
    obj->len = len;
    obj->holder = NULL;
    obj->readonly = readonly;
    obj->utf8 = false;
    return (PyObject *) obj;
}

bool DataProxy_IsGone(DataProxyObject *self)
{
    if (self->p_base.p_ptr || !self->len) return false;
    PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
    return true;
}

int DataProxy_Check(void *data, size_t len, size_t item_size)
{
    if (len > PY_SSIZE_T_MAX / item_size)
        PyErr_Format(PyExc_ValueError, "a length of %zd", (Py_ssize_t) len);
    else if (!data && len)
        PyErr_Format(PyExc_ValueError, "a NULL pointer with a length of %zu", len);
    else if (data)
    {
        const void *start = NULL;
        unsigned long size = 0;
        struct ss_access access;
        char *raw = ss_begin_access(&access, data);
        struct liballocs_err *err = __liballocs_get_alloc_info(raw, NULL, &start, &size, NULL, NULL);
        const size_t offset = raw - (const char *) start;
        // A string literal has no symbol: liballocs then gives the one before it
        size_t left = err || (offset >= size && Lent_IsStatic(raw)) ? len : offset >= size ? 0 : (size - offset) / item_size;
        ss_end_access(&access);
        if (len > left)
            PyErr_Format(PyExc_ValueError, "a length of %zu in a block of %zu", len, left);
    }
    return PyErr_Occurred() ? -1 : 0;
}

void DataProxy_Dealloc(DataProxyObject *self)
{
    Py_XDECREF(self->holder);
    Py_TYPE(self)->tp_free((PyObject *) self);
}

PyObject *TextProxy_Real(PyObject *obj)
{
    if (!Py_IS_TYPE(obj, &TextProxy_Type)) return Py_NewRef(obj);
    DataProxyObject *self = (DataProxyObject *) obj;
    if (!self->len) return PyUnicode_New(0, 0);
    if (DataProxy_IsGone(self)) return NULL;
    // May collect garbage, so allocate first and only then look at the memory
    PyObject *bytes = PyBytes_FromStringAndSize(NULL, self->len);
    if (!bytes) return NULL;
    struct ss_access access;
    memcpy(PyBytes_AS_STRING(bytes), ss_begin_access(&access, self->p_base.p_ptr), self->len);
    ss_end_access(&access);
    PyObject *str = self->utf8 ? PyUnicode_DecodeUTF8(PyBytes_AS_STRING(bytes), self->len, "replace")
        : PyUnicode_DecodeLatin1(PyBytes_AS_STRING(bytes), self->len, NULL);
    Py_DECREF(bytes);
    return str;
}

static PyObject *real_text(DataProxyObject *self)
{
    return TextProxy_Real((PyObject *) self);
}

// An argument of a str or bytes method: also what startswith takes in a tuple
static PyObject *real_argument(PyObject *arg)
{
    if (!PyTuple_CheckExact(arg)) return TextProxy_Real(arg);
    Py_ssize_t n = PyTuple_GET_SIZE(arg);
    PyObject *tuple = PyTuple_New(n);
    for (Py_ssize_t i = 0; tuple && i < n; ++i)
    {
        PyObject *item = real_argument(PyTuple_GET_ITEM(arg, i));
        if (!item) Py_CLEAR(tuple);
        else PyTuple_SET_ITEM(tuple, i, item);
    }
    return tuple;
}

static PyObject *call_real(PyObject *method, PyObject *args, PyObject *kwargs)
{
    PyObject *real = real_argument(args), *real_kwargs = NULL, *result = NULL;
    if (real && kwargs)
    {
        PyObject *key, *value;
        Py_ssize_t pos = 0;
        real_kwargs = PyDict_New();
        while (real_kwargs && PyDict_Next(kwargs, &pos, &key, &value))
        {
            PyObject *item = real_argument(value);
            if (!item || PyDict_SetItem(real_kwargs, key, item) < 0) Py_CLEAR(real_kwargs);
            Py_XDECREF(item);
        }
    }
    if (real && (real_kwargs || !kwargs)) result = PyObject_Call(method, real, real_kwargs);
    Py_XDECREF(real);
    Py_XDECREF(real_kwargs);
    return result;
}

static PyMethodDef call_real_def = {
    "method", (PyCFunction)(void (*)(void)) call_real, METH_VARARGS | METH_KEYWORDS, NULL
};

PyObject *DataProxy_GetAttr(DataProxyObject *self, PyObject *name, PyObject *(*real)(DataProxyObject *))
{
    PyObject *attr = PyObject_GenericGetAttr((PyObject *) self, name);
    if (attr || !PyErr_ExceptionMatches(PyExc_AttributeError)
            || (PyUnicode_GET_LENGTH(name) > 1 && PyUnicode_READ_CHAR(name, 0) == '_'))
        return attr;
    PyErr_Clear();
    PyObject *object = real(self);
    if (!object) return NULL;
    PyObject *method = PyObject_GetAttr(object, name);
    Py_DECREF(object);
    if (!method) return NULL;
    PyObject *function = PyCFunction_New(&call_real_def, method);
    Py_DECREF(method);
    return function;
}

static PyObject *text_getattr(DataProxyObject *self, PyObject *name)
{
    return DataProxy_GetAttr(self, name, real_text);
}

// Whether each byte is a character, as in Latin-1
SS_SCRUBBED(bool, is_bytewise, (DataProxyObject *self), (self))
{
    if (!self->utf8 || !self->p_base.p_ptr) return true;
    struct ss_access access;
    const unsigned char *data = ss_begin_access(&access, self->p_base.p_ptr);
    unsigned char any = 0;
    for (size_t i = 0; i < self->len; ++i) any |= data[i];
    ss_end_access(&access);
    return any < 0x80;
}

static Py_ssize_t text_length(DataProxyObject *self)
{
    if (is_bytewise(self)) return self->len;
    PyObject *text = real_text(self);
    Py_ssize_t len = text ? PyUnicode_GET_LENGTH(text) : -1;
    Py_XDECREF(text);
    return len;
}

SS_SCRUBBED(PyObject *, text_str, (DataProxyObject *self), (self))
{
    return real_text(self);
}

SS_SCRUBBED(Py_hash_t, text_hash, (DataProxyObject *self), (self))
{
    if (DataProxy_IsGone(self)) return -1;
    if (!is_bytewise(self))
    {
        PyObject *text = real_text(self);
        Py_hash_t hash = text ? PyObject_Hash(text) : -1;
        Py_XDECREF(text);
        return hash;
    }
    struct ss_access access;
    Py_hash_t hash = Py_HashBuffer(ss_begin_access(&access, self->p_base.p_ptr), self->len);
    ss_end_access(&access);
    return hash;
}

bool Text_Equal(void *text, size_t text_len, PyObject *other)
{
    struct ss_access access, other_access = { NULL };
    const char *data;
    size_t len;
    if (PyUnicode_Check(other))
    {
        if (PyUnicode_KIND(other) != PyUnicode_1BYTE_KIND) return false;
        data = PyUnicode_DATA(other);
        len = PyUnicode_GET_LENGTH(other);
    }
    else
    {
        data = ss_begin_access(&other_access, ((DataProxyObject *) other)->p_base.p_ptr);
        len = ((DataProxyObject *) other)->len;
    }
    bool equal = len == text_len;
    if (equal && len)
    {
        equal = !memcmp(ss_begin_access(&access, text), data, len);
        ss_end_access(&access);
    }
    ss_end_access(&other_access);
    return equal;
}

SS_SCRUBBED(PyObject *, text_compare, (PyObject *self, PyObject *other, int op), (self, other, op))
{
    if (!PyUnicode_Check(other) && !Py_IS_TYPE(other, &TextProxy_Type)) Py_RETURN_NOTIMPLEMENTED;
    if (DataProxy_IsGone((DataProxyObject *) self)
            || (!PyUnicode_Check(other) && DataProxy_IsGone((DataProxyObject *) other))) return NULL;
    // A subclass of str may compare in its own way
    if ((op == Py_EQ || op == Py_NE) && is_bytewise((DataProxyObject *) self)
        && (PyUnicode_CheckExact(other) || (!PyUnicode_Check(other) && is_bytewise((DataProxyObject *) other))))
    {
        DataProxyObject *text = (DataProxyObject *) self;
        return PyBool_FromLong(Text_Equal(text->p_base.p_ptr, text->len, other) == (op == Py_EQ));
    }
    PyObject *a = TextProxy_Real(self), *b = TextProxy_Real(other);
    PyObject *result = a && b ? PyObject_RichCompare(a, b, op) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

// f(a, b) with real strings for text proxies
static PyObject *on_real(PyObject *(*f)(PyObject *, PyObject *), PyObject *a, PyObject *b)
{
    a = TextProxy_Real(a);
    b = TextProxy_Real(b);
    PyObject *result = a && b ? f(a, b) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

SS_SCRUBBED(PyObject *, text_subscript, (PyObject *self, PyObject *index), (self, index))
{
    return on_real(PyObject_GetItem, self, index);
}

SS_SCRUBBED(int, text_contains, (PyObject *self, PyObject *sub), (self, sub))
{
    PyObject *text = TextProxy_Real(self), *what = TextProxy_Real(sub);
    int found = text && what ? PySequence_Contains(text, what) : -1;
    Py_XDECREF(text);
    Py_XDECREF(what);
    return found;
}

SS_SCRUBBED(PyObject *, text_iter, (PyObject *self), (self))
{
    PyObject *text = TextProxy_Real(self);
    PyObject *iter = text ? PyObject_GetIter(text) : NULL;
    Py_XDECREF(text);
    return iter;
}

static PyObject *text_add(PyObject *a, PyObject *b) { return on_real(PyNumber_Add, a, b); }
static PyObject *text_multiply(PyObject *a, PyObject *b) { return on_real(PyNumber_Multiply, a, b); }
static PyObject *text_remainder(PyObject *a, PyObject *b) { return on_real(PyNumber_Remainder, a, b); }

static PyObject *text_apply(PyObject *self, PyObject *(*f)(PyObject *))
{
    PyObject *text = TextProxy_Real(self);
    PyObject *result = text ? f(text) : NULL;
    Py_XDECREF(text);
    return result;
}

static PyObject *text_repr(PyObject *self) { return text_apply(self, PyObject_Repr); }
static PyObject *text_int(PyObject *self) { return text_apply(self, PyNumber_Long); }
static PyObject *text_float(PyObject *self) { return text_apply(self, PyFloat_FromString); }

static PyObject *text_format(PyObject *self, PyObject *spec)
{
    return on_real(PyObject_Format, self, spec);
}

static PyObject *text_fspath(PyObject *self, PyObject *noargs)
{
    return TextProxy_Real(self);
}

static PyObject *text_reduce(PyObject *self, PyObject *protocol)
{
    return Py_BuildValue("O(N)", &PyUnicode_Type, TextProxy_Real(self));
}

static PyObject *text_class(PyObject *self, void *closure)
{
    return Py_NewRef(&PyUnicode_Type);
}

static PyNumberMethods text_number = {
    .nb_add = text_add,
    .nb_multiply = text_multiply,
    .nb_remainder = text_remainder,
    .nb_int = text_int,
    .nb_float = text_float,
};

static PyObject *text_item(PyObject *self, Py_ssize_t i)
{
    PyObject *text = TextProxy_Real(self);
    PyObject *item = text ? PySequence_GetItem(text, i) : NULL;
    Py_XDECREF(text);
    return item;
}

static PySequenceMethods text_sequence = {
    .sq_length = (lenfunc) text_length,
    .sq_item = text_item,
    .sq_contains = text_contains,
};

static PyMappingMethods text_mapping = {
    .mp_length = (lenfunc) text_length,
    .mp_subscript = text_subscript,
};

static PyMethodDef text_methods[] = {
    {"__format__", text_format, METH_O, NULL},
    {"__fspath__", text_fspath, METH_NOARGS, NULL},
    {"__reduce_ex__", text_reduce, METH_O, NULL},
    {NULL}
};

static PyGetSetDef text_getset[] = {
    {"__class__", text_class, NULL, NULL, NULL},
    {NULL}
};

PyTypeObject TextProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.TextProxy",
    .tp_doc = "Text in foreign memory; looks like a str",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(DataProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .tp_dealloc = (destructor) DataProxy_Dealloc,
    .tp_getattro = (getattrofunc) text_getattr,
    .tp_str = (reprfunc) text_str,
    .tp_repr = text_repr,
    .tp_hash = (hashfunc) text_hash,
    .tp_richcompare = text_compare,
    .tp_iter = text_iter,
    .tp_as_number = &text_number,
    .tp_as_sequence = &text_sequence,
    .tp_as_mapping = &text_mapping,
    .tp_methods = text_methods,
    .tp_getset = text_getset,
};
