#include "foreign_library.h"
#include <linkpy_proxies.h>

static PyObject *type_of_shape; // int of a shape's address -> int of its uniqtype's

// The uniqtype of the shape's struct. NULL with an exception if liballocs has none,
// or another layout.
static const struct uniqtype *shape_type(const struct linkpy_shape *shape)
{
    if (!type_of_shape && !(type_of_shape = PyDict_New())) return NULL;
    PyObject *key = PyLong_FromVoidPtr((void *) shape), *known = NULL;
    if (!key || PyDict_GetItemRef(type_of_shape, key, &known) < 0)
    {
        Py_XDECREF(key);
        return NULL;
    }
    const struct uniqtype *type = NULL;
    if (known)
    {
        type = PyLong_AsVoidPtr(known);
        Py_DECREF(known);
        Py_DECREF(key);
        return type;
    }
    PyObject *symbol = PyBytes_FromFormat("__uniqtype__%s", shape->type);
    if (symbol) type = __liballocs_typestr_to_uniqtype(PyBytes_AS_STRING(symbol));
    Py_XDECREF(symbol);
    if (!type)
    {
        if (!PyErr_Occurred())
            PyErr_Format(PyExc_ValueError, "liballocs has no type 'struct %s'", shape->type);
    }
    else if (UNIQTYPE_SIZE_IN_BYTES(type) != shape->size)
    {
        PyErr_Format(PyExc_ValueError, "liballocs has a 'struct %s' of %u bytes, not %zu",
            shape->type, (unsigned) UNIQTYPE_SIZE_IN_BYTES(type), shape->size);
        type = NULL;
    }
    else
    {
        known = PyLong_FromVoidPtr((void *) type);
        if (!known || PyDict_SetItem(type_of_shape, key, known) < 0) type = NULL;
        Py_XDECREF(known);
    }
    Py_DECREF(key);
    return type;
}

static PyObject *lent_begin(void)
{
    ss_join();
    return Py_NewRef(Py_None);
}

static int lent_end(PyObject *call)
{
    return 0;
}

SS_SCRUBBED(PyObject *, lent_data, (void *data, size_t len, enum linkpy_kind kind, PyObject *call), (data, len, kind, call))
{
    if (DataProxy_Check(data, len) < 0) return NULL;
    return DataProxy_New(kind == LINKPY_TEXT ? &TextProxy_Type : &BytesProxy_Type, data, len);
}

SS_SCRUBBED(PyObject *, lent_struct, (void *address, const struct linkpy_shape *shape, PyObject *call), (address, shape, call))
{
    if (shape->type && !shape_type(shape)) return NULL;
    struct ss_access access;
    char *raw = ss_begin_access(&access, address);
    void *data;
    size_t len;
    memcpy(&data, raw + shape->data, sizeof data);
    memcpy(&len, raw + shape->len, sizeof len);
    ss_end_access(&access);
    switch (shape->kind)
    {
        case LINKPY_TEXT:
        case LINKPY_BYTES:
            return lent_data(data, len, shape->kind, call);
        default:
            PyErr_SetString(PyExc_NotImplementedError, "a shape of this kind");
            return NULL;
    }
}

SS_SCRUBBED(PyObject *, lent_adopt, (void *block, ptrdiff_t len), (block, len))
{
    const void *start;
    unsigned long size;
    struct ss_access access;
    void *raw = ss_begin_access(&access, block);
    struct liballocs_err *err = __liballocs_get_alloc_info(raw, NULL, &start, &size, NULL, NULL);
    DataProxyObject *obj = NULL;
    ProxyObject *holder = NULL;
    if (err || start != raw)
        PyErr_Format(PyExc_ValueError, "%p is no block that C can give away", block);
    else if (len >= 0 && (size_t) len > size)
        PyErr_Format(PyExc_ValueError, "a length of %zd in a block of %lu", (Py_ssize_t) len, size);
    else if (!(holder = Proxy_GetOrCreateBase(block)))
    {
        if (!PyErr_Occurred()) PyErr_Format(PyExc_ValueError, "%p cannot be kept", block);
    }
    else
    {
        // The block is Python's now. Alaska counts what C still has of an object
        // with a handle, so its own hold stays, and frees it after both.
        if (!ss_is_handle(block)) totally_free(raw);
        obj = (DataProxyObject *) DataProxy_New(&BytesProxy_Type, block, len < 0 ? size : (size_t) len);
        if (obj) obj->holder = (ProxyObject *) Py_NewRef(holder);
    }
    Py_XDECREF(holder);
    ss_end_access(&access);
    return (PyObject *) obj;
}

static int lent_data_of(PyObject *object, void **data, size_t *len)
{
    if (!Py_IS_TYPE(object, &TextProxy_Type) && !Py_IS_TYPE(object, &BytesProxy_Type)) return 0;
    *data = ((DataProxyObject *) object)->p_base.p_ptr;
    *len = ((DataProxyObject *) object)->len;
    return 1;
}

static const struct linkpy_proxies linkpy_proxies = {
    .version = LINKPY_PROXIES_VERSION,
    .begin = lent_begin,
    .end = lent_end,
    .lend = lent_struct,
    .lend_data = lent_data,
    .adopt = lent_adopt,
    .data_of = lent_data_of,
};

PyObject *Linkpy_NewCapsule(void)
{
    return PyCapsule_New((void *) &linkpy_proxies, "allocs._linkpy", NULL);
}
