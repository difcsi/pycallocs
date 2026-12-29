#include "foreign_library.h"

// Looks like a memoryview of a bytes proxy. It has no address, but refers to that proxy
// and goes through it, so that it stays right when Alaska moves the memory and when
// the call that lent it returns. One dimension, of single bytes.
typedef struct {
    ProxyObject p_base;
    DataProxyObject *of; // NULL once released
    Py_ssize_t start, len, step;
    bool readonly;
    char format; // B, b or c
} ViewProxyObject;

static PyObject *new_view(DataProxyObject *of, Py_ssize_t start, Py_ssize_t len, Py_ssize_t step, bool readonly, char format)
{
    ViewProxyObject *self = PyObject_New(ViewProxyObject, &ViewProxy_Type);
    if (!self) return NULL;
    self->p_base.p_ptr = of->p_base.p_ptr;
    self->of = (DataProxyObject *) Py_NewRef(of);
    self->start = start;
    self->len = len;
    self->step = step;
    self->readonly = readonly;
    self->format = format;
    return (PyObject *) self;
}

static void view_dealloc(ViewProxyObject *self)
{
    Py_XDECREF(self->of);
    Py_TYPE(self)->tp_free((PyObject *) self);
}

static bool is_released(ViewProxyObject *self)
{
    if (self->of) return DataProxy_IsGone(self->of);
    PyErr_SetString(PyExc_ValueError, "operation forbidden on released memoryview object");
    return true;
}

static Py_ssize_t view_length(ViewProxyObject *self)
{
    return is_released(self) ? -1 : self->len;
}

// A bytes with what it has now
static PyObject *view_tobytes(ViewProxyObject *self, PyObject *noargs)
{
    if (is_released(self)) return NULL;
    PyObject *bytes = PyBytes_FromStringAndSize(NULL, self->len);
    if (!bytes || !self->len) return bytes;
    char *to = PyBytes_AS_STRING(bytes);
    struct ss_access access;
    const char *from = (char *) ss_begin_access(&access, self->of->p_base.p_ptr) + self->start;
    if (self->step == 1) memcpy(to, from, self->len);
    else for (Py_ssize_t i = 0; i < self->len; ++i) to[i] = from[i * self->step];
    ss_end_access(&access);
    return bytes;
}

static PyObject *item(ViewProxyObject *self, char byte)
{
    if (self->format == 'c') return PyBytes_FromStringAndSize(&byte, 1);
    return PyLong_FromLong(self->format == 'b' ? (signed char) byte : (unsigned char) byte);
}

SS_SCRUBBED(PyObject *, view_item, (ViewProxyObject *self, Py_ssize_t i), (self, i))
{
    if (is_released(self)) return NULL;
    if (i < 0 || i >= self->len)
    {
        PyErr_SetString(PyExc_IndexError, "index out of bounds on dimension 1");
        return NULL;
    }
    struct ss_access access;
    char byte = ((char *) ss_begin_access(&access, self->of->p_base.p_ptr))[self->start + i * self->step];
    ss_end_access(&access);
    return item(self, byte);
}

static int index_of(ViewProxyObject *self, PyObject *index, Py_ssize_t *i)
{
    if (!PyIndex_Check(index))
    {
        PyErr_SetString(PyExc_TypeError, "memoryview: invalid slice key");
        return -1;
    }
    *i = PyNumber_AsSsize_t(index, PyExc_IndexError);
    if (*i == -1 && PyErr_Occurred()) return -1;
    if (*i < 0) *i += self->len;
    return 0;
}

static PyObject *view_subscript(ViewProxyObject *self, PyObject *index)
{
    Py_ssize_t i, stop, step;
    if (is_released(self)) return NULL;
    if (!PySlice_Check(index)) return index_of(self, index, &i) < 0 ? NULL : view_item(self, i);
    if (PySlice_Unpack(index, &i, &stop, &step) < 0) return NULL;
    Py_ssize_t len = PySlice_AdjustIndices(self->len, &i, &stop, step);
    return new_view(self->of, self->start + i * self->step, len, self->step * step, self->readonly, self->format);
}

// The byte for value in the view's format, or -1 with an exception
static int byte_of(ViewProxyObject *self, PyObject *value)
{
    if (self->format == 'c')
    {
        if (PyBytes_Check(value) && PyBytes_GET_SIZE(value) == 1) return (unsigned char) PyBytes_AS_STRING(value)[0];
        PyErr_Format(PyBytes_Check(value) ? PyExc_ValueError : PyExc_TypeError, "memoryview: invalid value for format 'c'");
        return -1;
    }
    PyObject *number = PyNumber_Index(value);
    if (!number)
    {
        if (PyErr_ExceptionMatches(PyExc_TypeError)) PyErr_Format(PyExc_TypeError, "memoryview: invalid type for format '%c'", self->format);
        return -1;
    }
    int overflow;
    long n = PyLong_AsLongAndOverflow(number, &overflow);
    Py_DECREF(number);
    if (!overflow && (self->format == 'b' ? n >= -128 && n < 128 : n >= 0 && n < 256)) return (unsigned char) n;
    PyErr_Format(PyExc_ValueError, "memoryview: invalid value for format '%c'", self->format);
    return -1;
}

SS_SCRUBBED(int, view_ass_subscript, (ViewProxyObject *self, PyObject *index, PyObject *value), (self, index, value))
{
    if (is_released(self)) return -1;
    if (self->readonly || !value)
    {
        PyErr_SetString(PyExc_TypeError, self->readonly ? "cannot modify read-only memory" : "cannot delete memory");
        return -1;
    }
    struct ss_access access;
    Py_ssize_t i, stop, step;
    if (!PySlice_Check(index))
    {
        if (index_of(self, index, &i) < 0) return -1;
        if (i < 0 || i >= self->len)
        {
            PyErr_SetString(PyExc_IndexError, "index out of bounds on dimension 1");
            return -1;
        }
        int byte = byte_of(self, value);
        if (byte < 0 || is_released(self)) return -1;
        ((char *) ss_begin_access(&access, self->of->p_base.p_ptr))[self->start + i * self->step] = byte;
        ss_end_access(&access);
        return 0;
    }
    if (PySlice_Unpack(index, &i, &stop, &step) < 0) return -1;
    Py_ssize_t len = PySlice_AdjustIndices(self->len, &i, &stop, step);
    // Of the bytes themselves, which may be this memory
    if (!PyObject_CheckBuffer(value))
    {
        PyErr_Format(PyExc_TypeError, "a bytes-like object is required, not '%T'", value);
        return -1;
    }
    PyObject *from = PyBytes_FromObject(value);
    if (!from) return -1;
    if (PyBytes_GET_SIZE(from) != len) PyErr_SetString(PyExc_ValueError, "memoryview assignment: lvalue and rvalue have different structures");
    else if (!is_released(self) && len)
    {
        char *to = (char *) ss_begin_access(&access, self->of->p_base.p_ptr) + self->start + i * self->step;
        for (Py_ssize_t n = 0; n < len; ++n) to[n * step * self->step] = PyBytes_AS_STRING(from)[n];
        ss_end_access(&access);
    }
    Py_DECREF(from);
    return PyErr_Occurred() ? -1 : 0;
}

// For C code: the proxy's own buffer where the bytes lie together, else a copy
static int view_getbuffer(ViewProxyObject *self, Py_buffer *view, int flags)
{
    view->obj = NULL;
    if (is_released(self)) return -1;
    if (self->readonly && flags & PyBUF_WRITABLE)
    {
        PyErr_SetString(PyExc_BufferError, "memoryview: underlying buffer is not writable");
        return -1;
    }
    if (self->step != 1 && self->len > 1)
    {
        if ((flags & PyBUF_STRIDES) != PyBUF_STRIDES)
        {
            PyErr_SetString(PyExc_BufferError, "memoryview: underlying buffer is not C-contiguous");
            return -1;
        }
        PyObject *copy = view_tobytes(self, NULL);
        int r = copy ? PyObject_GetBuffer(copy, view, flags) : -1;
        Py_XDECREF(copy);
        return r;
    }
    if (PyObject_GetBuffer((PyObject *) self->of, view, flags) < 0) return -1;
    view->buf = (char *) view->buf + (self->len ? self->start : 0);
    view->len = self->len;
    view->readonly |= self->readonly;
    return 0;
}


static PyObject *view_compare(PyObject *self, PyObject *other, int op)
{
    if (!PyObject_CheckBuffer(other) || (op != Py_EQ && op != Py_NE)) Py_RETURN_NOTIMPLEMENTED;
    if (!((ViewProxyObject *) self)->of) return PyBool_FromLong((self == other) == (op == Py_EQ));
    PyObject *a = view_tobytes((ViewProxyObject *) self, NULL), *b = a ? PyBytes_FromObject(other) : NULL;
    PyObject *result = b ? PyObject_RichCompare(a, b, op) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

static Py_hash_t view_hash(ViewProxyObject *self)
{
    if (!self->readonly)
    {
        PyErr_SetString(PyExc_ValueError, "cannot hash writable memoryview object");
        return -1;
    }
    PyObject *bytes = view_tobytes(self, NULL);
    Py_hash_t hash = bytes ? PyObject_Hash(bytes) : -1;
    Py_XDECREF(bytes);
    return hash;
}

static PyObject *view_repr(ViewProxyObject *self)
{
    return PyUnicode_FromFormat(self->of ? "<memory at %p>" : "<released memory at %p>", self);
}

static PyObject *view_tolist(PyObject *self, PyObject *noargs)
{
    return is_released((ViewProxyObject *) self) ? NULL : PySequence_List(self);
}

static PyObject *call_on_bytes(PyObject *self, const char *name, PyObject *args, PyObject *kwargs)
{
    PyObject *bytes = view_tobytes((ViewProxyObject *) self, NULL);
    PyObject *method = bytes ? PyObject_GetAttrString(bytes, name) : NULL;
    PyObject *result = method ? PyObject_Call(method, args, kwargs) : NULL;
    Py_XDECREF(method);
    Py_XDECREF(bytes);
    return result;
}

static PyObject *view_hex(PyObject *self, PyObject *args, PyObject *kwargs)
{
    return call_on_bytes(self, "hex", args, kwargs);
}

static PyObject *view_count(PyObject *self, PyObject *value)
{
    PyObject *list = view_tolist(self, NULL);
    Py_ssize_t n = list ? PySequence_Count(list, value) : -1;
    Py_XDECREF(list);
    return n < 0 ? NULL : PyLong_FromSsize_t(n);
}

static PyObject *view_index(PyObject *self, PyObject *args)
{
    PyObject *list = view_tolist(self, NULL), *method = list ? PyObject_GetAttrString(list, "index") : NULL;
    PyObject *result = method ? PyObject_Call(method, args, NULL) : NULL;
    if (!result && PyErr_ExceptionMatches(PyExc_ValueError)) PyErr_SetString(PyExc_ValueError, "memoryview.index(x): x not found");
    Py_XDECREF(method);
    Py_XDECREF(list);
    return result;
}

static PyObject *view_cast(ViewProxyObject *self, PyObject *args, PyObject *kwargs)
{
    static char *names[] = { "format", "shape", NULL };
    const char *format;
    PyObject *shape = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "s|O", names, &format, &shape) || is_released(self)) return NULL;
    if (*format == '@') ++format;
    if (shape || !*format || format[1] || !strchr("Bbc", *format))
    {
        PyErr_SetString(PyExc_ValueError, "memoryview: a view of C's memory is of single bytes, formats 'B', 'b' and 'c'");
        return NULL;
    }
    if (self->step != 1)
    {
        PyErr_SetString(PyExc_TypeError, "memoryview: casts are restricted to C-contiguous views");
        return NULL;
    }
    return new_view(self->of, self->start, self->len, 1, self->readonly, *format);
}

static PyObject *view_toreadonly(ViewProxyObject *self, PyObject *noargs)
{
    return is_released(self) ? NULL : new_view(self->of, self->start, self->len, self->step, true, self->format);
}

static PyObject *view_release(ViewProxyObject *self, PyObject *noargs)
{
    Py_CLEAR(self->of);
    Py_RETURN_NONE;
}

static PyObject *view_enter(ViewProxyObject *self, PyObject *noargs)
{
    return is_released(self) ? NULL : Py_NewRef(self);
}

static PyObject *view_exit(ViewProxyObject *self, PyObject *args)
{
    return view_release(self, NULL);
}

enum attribute { OBJ, NBYTES, ITEMSIZE, FORMAT, NDIM, SHAPE, STRIDES, SUBOFFSETS, READONLY, CONTIGUOUS };

static PyObject *view_attribute(ViewProxyObject *self, void *which)
{
    if (is_released(self)) return NULL;
    switch ((enum attribute) (intptr_t) which)
    {
        case OBJ: return Py_NewRef(self->of);
        case NBYTES: return PyLong_FromSsize_t(self->len);
        case FORMAT: return PyUnicode_FromFormat("%c", self->format);
        case SHAPE: return Py_BuildValue("(n)", self->len);
        case STRIDES: return Py_BuildValue("(n)", self->step);
        case SUBOFFSETS: return PyTuple_New(0);
        case READONLY: return PyBool_FromLong(self->readonly);
        case CONTIGUOUS: return PyBool_FromLong(self->step == 1 || self->len <= 1);
        default: return PyLong_FromLong(1);
    }
}

static PyObject *view_class(PyObject *self, void *closure)
{
    return Py_NewRef(&PyMemoryView_Type);
}

#define ATTRIBUTE(name, which) {name, (getter) view_attribute, NULL, NULL, (void *) (intptr_t) which}
static PyGetSetDef view_getset[] = {
    {"__class__", view_class, NULL, NULL, NULL},
    ATTRIBUTE("obj", OBJ),
    ATTRIBUTE("nbytes", NBYTES),
    ATTRIBUTE("itemsize", ITEMSIZE),
    ATTRIBUTE("format", FORMAT),
    ATTRIBUTE("ndim", NDIM),
    ATTRIBUTE("shape", SHAPE),
    ATTRIBUTE("strides", STRIDES),
    ATTRIBUTE("suboffsets", SUBOFFSETS),
    ATTRIBUTE("readonly", READONLY),
    ATTRIBUTE("contiguous", CONTIGUOUS),
    ATTRIBUTE("c_contiguous", CONTIGUOUS),
    ATTRIBUTE("f_contiguous", CONTIGUOUS),
    {NULL}
};

static PyMethodDef view_methods[] = {
    {"tobytes", (PyCFunction) view_tobytes, METH_NOARGS, NULL},
    {"tolist", view_tolist, METH_NOARGS, NULL},
    {"hex", (PyCFunction)(void (*)(void)) view_hex, METH_VARARGS | METH_KEYWORDS, NULL},
    {"count", view_count, METH_O, NULL},
    {"index", view_index, METH_VARARGS, NULL},
    {"cast", (PyCFunction)(void (*)(void)) view_cast, METH_VARARGS | METH_KEYWORDS, NULL},
    {"toreadonly", (PyCFunction) view_toreadonly, METH_NOARGS, NULL},
    {"release", (PyCFunction) view_release, METH_NOARGS, NULL},
    {"__enter__", (PyCFunction) view_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction) view_exit, METH_VARARGS, NULL},
    {NULL}
};

static PySequenceMethods view_sequence = {
    .sq_length = (lenfunc) view_length,
    .sq_item = (ssizeargfunc) view_item,
};

static PyMappingMethods view_mapping = {
    .mp_length = (lenfunc) view_length,
    .mp_subscript = (binaryfunc) view_subscript,
    .mp_ass_subscript = (objobjargproc) view_ass_subscript,
};

static PyBufferProcs view_buffer = {
    .bf_getbuffer = (getbufferproc) view_getbuffer,
};

PyTypeObject ViewProxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.ViewProxy",
    .tp_doc = "Looks like a memoryview of bytes in foreign memory",
    .tp_base = &Proxy_Type,
    .tp_basicsize = sizeof(ViewProxyObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_SEQUENCE,
    .tp_dealloc = (destructor) view_dealloc,
    .tp_repr = (reprfunc) view_repr,
    .tp_hash = (hashfunc) view_hash,
    .tp_richcompare = view_compare,
    .tp_as_sequence = &view_sequence,
    .tp_as_mapping = &view_mapping,
    .tp_as_buffer = &view_buffer,
    .tp_methods = view_methods,
    .tp_getset = view_getset,
};

static newfunc real_new;

static PyObject *memoryview_new(PyTypeObject *type, PyObject *args, PyObject *kwargs)
{
    PyObject *obj = NULL;
    if (type == &PyMemoryView_Type)
    {
        if (PyTuple_GET_SIZE(args) == 1 && !kwargs) obj = PyTuple_GET_ITEM(args, 0);
        else if (PyTuple_GET_SIZE(args) == 0 && kwargs && PyDict_GET_SIZE(kwargs) == 1) obj = PyDict_GetItemString(kwargs, "object");
    }
    if (obj && Py_IS_TYPE(obj, &BytesProxy_Type))
    {
        DataProxyObject *of = (DataProxyObject *) obj;
        return DataProxy_IsGone(of) ? NULL : new_view(of, 0, of->len, 1, of->readonly, 'B');
    }
    if (obj && Py_IS_TYPE(obj, &ViewProxy_Type))
    {
        ViewProxyObject *view = (ViewProxyObject *) obj;
        return is_released(view) ? NULL : new_view(view->of, view->start, view->len, view->step, view->readonly, view->format);
    }
    return real_new(type, args, kwargs);
}

void ViewProxy_Install(void)
{
    if (real_new) return;
    real_new = PyMemoryView_Type.tp_new;
    PyMemoryView_Type.tp_new = memoryview_new;
}
