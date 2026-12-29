#include "lent.h"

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
    if (DataProxy_Check(data, len, 1) < 0) return NULL;
    return DataProxy_New(kind == LINKPY_TEXT ? &TextProxy_Type : &BytesProxy_Type, data, len);
}

// The type of what a struct of this type has at offset; an item's own at 0
static const struct uniqtype *type_at(const struct uniqtype *type, size_t offset)
{
    while (type && UNIQTYPE_IS_COMPOSITE_TYPE(type))
    {
        const struct uniqtype *member = NULL;
        for (unsigned i = 0; i < type->un.composite.nmemb; ++i)
        {
            const struct uniqtype_rel_info *info = &type->related[i];
            size_t start = info->un.memb.off;
            if (offset < start || offset - start >= UNIQTYPE_SIZE_IN_BYTES(info->un.memb.ptr)) continue;
            member = info->un.memb.ptr;
            offset -= start;
            break;
        }
        type = member;
    }
    return offset == 0 ? type : NULL;
}

SS_SCRUBBED(PyObject *, lent_struct, (void *address, const struct linkpy_shape *shape, PyObject *call), (address, shape, call))
{
    const struct uniqtype *type = NULL;
    if (shape->type && !(type = shape_type(shape))) return NULL;
    if (shape->kind == LINKPY_VALUE) return shape->value(address, call);
    if (shape->kind == LINKPY_MEMBERS)
        return LentProxy_New(&MembersProxy_Type, address, 0, shape, type, call);

    struct ss_access access;
    char *raw = ss_begin_access(&access, address);
    void *data;
    size_t len;
    memcpy(&data, raw + shape->data, sizeof data);
    memcpy(&len, raw + shape->len, sizeof len);
    ss_end_access(&access);
    if (shape->kind == LINKPY_TEXT || shape->kind == LINKPY_BYTES) return lent_data(data, len, shape->kind, call);

    const struct uniqtype *items = type_at(type, shape->data);
    items = items ? UNIQTYPE_POINTEE_TYPE(items) : NULL;
    if (!items || UNIQTYPE_SIZE_IN_BYTES(items) != shape->item_size)
    {
        PyErr_Format(PyExc_ValueError, "liballocs has other items in 'struct %s'", shape->type);
        return NULL;
    }
    if (DataProxy_Check(data, len, shape->item_size) < 0) return NULL;
    return LentProxy_New(shape->kind == LINKPY_DICT ? &DictProxy_Type : &ListProxy_Type, data, len, shape, items, call);
}

PyObject *LentProxy_New(PyTypeObject *type, void *data, size_t len, const struct linkpy_shape *shape,
    const struct uniqtype *uniqtype, PyObject *call)
{
    LentProxyObject *self = PyType_IS_GC(type) ? PyObject_GC_New(LentProxyObject, type)
        : PyObject_New(LentProxyObject, type);
    if (!self) return NULL;
    self->p_base.p_ptr = data;
    self->len = len;
    self->shape = shape;
    self->type = uniqtype;
    self->call = Py_XNewRef(call);
    self->own = NULL;
    self->changed = false;
    if (PyType_IS_GC(type)) PyObject_GC_Track(self);
    return (PyObject *) self;
}

void LentProxy_Dealloc(LentProxyObject *self)
{
    if (PyType_IS_GC(Py_TYPE(self))) PyObject_GC_UnTrack(self);
    Py_CLEAR(self->own);
    Py_CLEAR(self->call);
    Py_TYPE(self)->tp_free((PyObject *) self);
}

static ForeignTypeObject *number_type(LentProxyObject *self, size_t offset)
{
    const struct uniqtype *type = type_at(self->type, offset % (self->shape->kind == LINKPY_MEMBERS ?
        self->shape->size : self->shape->item_size));
    ForeignTypeObject *ftype = type ? ForeignType_GetOrCreate(type) : NULL;
    if (!ftype && !PyErr_Occurred())
        PyErr_Format(PyExc_ValueError, "liballocs has another 'struct %s'", self->shape->type);
    return ftype;
}

SS_SCRUBBED(PyObject *, lent_read, (LentProxyObject *self, size_t offset, const struct linkpy_slot *slot), (self, offset, slot))
{
    char *address = (char *) self->p_base.p_ptr + offset;
    if (slot->shape && !slot->pointer) return lent_struct(address, slot->shape, self->call);

    ForeignTypeObject *ftype = NULL;
    if (!slot->shape && !(ftype = number_type(self, offset))) return NULL;
    struct ss_access access;
    void *raw = ss_begin_access(&access, address);
    void *pointer = NULL;
    PyObject *number = NULL;
    if (slot->shape) memcpy(&pointer, raw, sizeof pointer);
    else number = ftype->ft_getfrom(raw, ftype);
    ss_end_access(&access);
    Py_XDECREF(ftype);
    if (!slot->shape) return number;
    return pointer ? lent_struct(pointer, slot->shape, self->call) : Py_NewRef(Py_None);
}

PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    return lent_read(self, offset, slot);
}

SS_SCRUBBED(int, lent_write, (LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value), (self, offset, slot, value))
{
    if (slot->shape)
    {
        PyErr_SetString(PyExc_TypeError, "only numbers in C's memory can be assigned");
        return -1;
    }
    ForeignTypeObject *ftype = number_type(self, offset);
    if (!ftype) return -1;
    struct ss_access access;
    int r = ftype->ft_storeinto(value, ss_begin_access(&access, (char *) self->p_base.p_ptr + offset), ftype);
    ss_end_access(&access);
    Py_DECREF(ftype);
    return r;
}

int LentProxy_Write(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value)
{
    return lent_write(self, offset, slot, value);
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
