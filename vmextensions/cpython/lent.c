#include "lent.h"
#include <dlfcn.h>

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

// What a call lends. It refers to every proxy until the call has returned; what Python
// then still has is settled: it keeps C's memory where that can be, and else a copy.
typedef struct {
    PyObject_HEAD
    enum { LENDING, SETTLING, RETURNED } state;
    PyObject *lent; // list; None for one that was dropped
    PyObject *seen; // while settling: (address, type or shape, length) -> its one proxy
} LentCallObject;

static int call_traverse(LentCallObject *self, visitproc visit, void *arg)
{
    Py_VISIT(self->lent);
    Py_VISIT(self->seen);
    return 0;
}

static int call_clear(LentCallObject *self)
{
    Py_CLEAR(self->lent);
    Py_CLEAR(self->seen);
    return 0;
}

static void call_dealloc(LentCallObject *self)
{
    PyObject_GC_UnTrack(self);
    call_clear(self);
    PyObject_GC_Del(self);
}

PyTypeObject LentCall_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.LentCall",
    .tp_doc = "A call from C that lends memory to Python",
    .tp_basicsize = sizeof(LentCallObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_HAVE_GC,
    .tp_dealloc = (destructor) call_dealloc,
    .tp_traverse = (traverseproc) call_traverse,
    .tp_clear = (inquiry) call_clear,
};

static PyObject *lent_begin(void)
{
    ss_join();
    LentCallObject *call = PyObject_GC_New(LentCallObject, &LentCall_Type);
    if (!call) return NULL;
    call->state = LENDING;
    call->lent = call->seen = NULL;
    PyObject_GC_Track(call);
    return (PyObject *) call;
}

bool Lent_CanStay(void *data)
{
    Dl_info info;
    return ss_is_handle(data) || dladdr(data, &info)
        || SS_ALLOCATOR_HAS_LIFETIMES(ss_alloc_get_allocator(data));
}

int Lent_Keep(void **data, size_t size, ProxyObject **holder, bool *copy)
{
    Dl_info info;
    if (*holder || !*data || !size || (!ss_is_handle(*data) && dladdr(*data, &info))) return 0;
    *holder = Proxy_GetOrCreateBase(*data);
    if (*holder) return 0;
    if (PyErr_Occurred()) return -1;

    void *block = totally_malloc(size);
    if (!block)
    {
        PyErr_NoMemory();
        return -1;
    }
    memcpy(block, *data, size);
    *holder = Proxy_GetOrCreateBase(block);
    if (!*holder)
    {
        free(block);
        if (!PyErr_Occurred()) PyErr_SetString(PyExc_RuntimeError, "cannot keep a copy of C's memory");
        return -1;
    }
    totally_free(block); // the holder has it
    *data = block;
    *copy = true;
    return 0;
}

static bool is_data(PyObject *proxy)
{
    return Py_IS_TYPE(proxy, &TextProxy_Type) || Py_IS_TYPE(proxy, &BytesProxy_Type);
}

static PyObject *seen_key(void *address, const void *what, size_t len)
{
    return Py_BuildValue("(KKn)", (unsigned long long) address, (unsigned long long) what, (Py_ssize_t) len);
}

static PyObject *key_of(PyObject *proxy)
{
    if (is_data(proxy))
        return seen_key(((DataProxyObject *) proxy)->p_base.p_ptr, Py_TYPE(proxy), ((DataProxyObject *) proxy)->len);
    LentProxyObject *lent = (LentProxyObject *) proxy;
    return seen_key(lent->p_base.p_ptr, lent->shape, lent->len);
}

// The proxy that a call being settled has for this already: 1, 0, or -1 with an exception
static int call_find(PyObject *call, void *address, const void *what, size_t len, PyObject **proxy)
{
    *proxy = NULL;
    if (!call || ((LentCallObject *) call)->state != SETTLING) return 0;
    PyObject *key = seen_key(address, what, len);
    int found = key ? PyDict_GetItemRef(((LentCallObject *) call)->seen, key, proxy) : -1;
    Py_XDECREF(key);
    return found;
}

static int settle(PyObject *proxy)
{
    if (proxy == Py_None) return 0;
    if (is_data(proxy))
    {
        DataProxyObject *data = (DataProxyObject *) proxy;
        return Lent_Keep(&data->p_base.p_ptr, data->len, &data->holder, &data->copy);
    }
    LentProxyObject *self = (LentProxyObject *) proxy;
    if (self->kept || self->changed) return 0;
    if (self->own)
    {
        self->changed = true; // it has all items, each settled for itself
        return 0;
    }
    const bool members = self->shape->kind == LINKPY_MEMBERS;
    const size_t items = members ? 1 : self->len, item_size = members ? self->shape->size : self->shape->item_size;
    PyObject *kept = PyDict_New();
    for (size_t i = 0; kept && i < items; ++i)
        for (size_t j = 0; kept && j < self->shape->slot_count; ++j)
        {
            const struct linkpy_slot *slot = &self->shape->slots[j];
            if (!slot->shape) continue;
            PyObject *offset = PyLong_FromSize_t(i * item_size + slot->offset);
            PyObject *value = offset ? LentProxy_Read(self, i * item_size + slot->offset, slot) : NULL;
            if (!value || PyDict_SetItem(kept, offset, value) < 0) Py_CLEAR(kept);
            Py_XDECREF(value);
            Py_XDECREF(offset);
        }
    if (!kept) return -1;
    self->kept = kept;
    return Lent_Keep(&self->p_base.p_ptr, items * item_size, &self->holder, &self->copy);
}

// C's memory is gone, and so is what a proxy that could not be settled had
static void empty(PyObject *proxy)
{
    if (proxy == Py_None) return;
    if (is_data(proxy))
    {
        if (!((DataProxyObject *) proxy)->holder) ((DataProxyObject *) proxy)->len = 0;
        return;
    }
    LentProxyObject *self = (LentProxyObject *) proxy;
    if (self->holder || self->changed) return;
    self->len = 0;
    if (!self->kept) self->kept = PyDict_New();
    if (self->shape->kind == LINKPY_MEMBERS) self->p_base.p_ptr = NULL;
}

// Settles all of call->lent, to which each adds what it leads to
static int settle_all(LentCallObject *call)
{
    int r = 0;
    call->state = SETTLING;
    call->seen = PyDict_New();
    if (!call->seen) r = -1;
    for (Py_ssize_t i = 0; r == 0 && i < PyList_GET_SIZE(call->lent); ++i)
    {
        PyObject *proxy = PyList_GET_ITEM(call->lent, i);
        if (proxy == Py_None) continue;
        PyObject *key = key_of(proxy);
        if (!key || PyDict_SetItem(call->seen, key, proxy) < 0) r = -1;
        Py_XDECREF(key);
    }
    for (Py_ssize_t i = 0; r == 0 && i < PyList_GET_SIZE(call->lent); ++i)
        r = settle(PyList_GET_ITEM(call->lent, i));
    if (r < 0)
        for (Py_ssize_t i = 0; i < PyList_GET_SIZE(call->lent); ++i) empty(PyList_GET_ITEM(call->lent, i));
    call->state = RETURNED;
    Py_CLEAR(call->seen);
    Py_CLEAR(call->lent);
    return r;
}

static int lent_end(PyObject *obj)
{
    LentCallObject *call = (LentCallObject *) obj;
    if (call->state != LENDING) return 0;
    bool kept = false;
    // In the order they were made: what only a dropped one had is then dropped as well
    for (Py_ssize_t i = 0; call->lent && i < PyList_GET_SIZE(call->lent); ++i)
    {
        PyObject *proxy = PyList_GET_ITEM(call->lent, i);
        if (Py_REFCNT(proxy) == 1) PyList_SetItem(call->lent, i, Py_NewRef(Py_None));
        else kept = true;
    }
    if (kept) return settle_all(call);
    Py_CLEAR(call->lent);
    call->state = RETURNED;
    return 0;
}

// Has the call know of a new proxy. Steals it, and returns it, or NULL.
static PyObject *call_add(PyObject *obj, PyObject *proxy)
{
    LentCallObject *call = (LentCallObject *) obj;
    if (!proxy || !call) return proxy;
    if (!call->lent && !(call->lent = PyList_New(0))) goto fail;
    if (PyList_Append(call->lent, proxy) < 0) goto fail;
    if (call->state == SETTLING)
    {
        PyObject *key = key_of(proxy);
        int r = key ? PyDict_SetItem(call->seen, key, proxy) : -1;
        Py_XDECREF(key);
        if (r < 0) goto fail;
    }
    if (call->state == RETURNED && settle_all(call) < 0) goto fail;
    return proxy;
fail:
    Py_DECREF(proxy);
    return NULL;
}

SS_SCRUBBED(PyObject *, lent_data, (void *data, size_t len, enum linkpy_kind kind, PyObject *call), (data, len, kind, call))
{
    PyTypeObject *type = kind == LINKPY_TEXT ? &TextProxy_Type : &BytesProxy_Type;
    PyObject *proxy;
    if (DataProxy_Check(data, len, 1) < 0 || call_find(call, data, type, len, &proxy) < 0) return NULL;
    return proxy ? proxy : call_add(call, DataProxy_New(type, data, len));
}

static PyObject *new_lent(PyTypeObject *type, void *data, size_t len, const struct linkpy_shape *shape,
    const struct uniqtype *uniqtype, PyObject *call)
{
    PyObject *proxy;
    if (call_find(call, data, shape, len, &proxy) < 0) return NULL;
    if (proxy) return proxy;
    LentProxyObject *self = PyObject_GC_New(LentProxyObject, type);
    if (!self) return NULL;
    self->p_base.p_ptr = data;
    self->len = len;
    self->shape = shape;
    self->type = uniqtype;
    self->call = Py_XNewRef(call);
    self->own = self->kept = NULL;
    self->holder = NULL;
    self->changed = self->copy = false;
    PyObject_GC_Track(self);
    return call_add(call, (PyObject *) self);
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
        return new_lent(&MembersProxy_Type, address, 0, shape, type, call);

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
    return new_lent(shape->kind == LINKPY_DICT ? &DictProxy_Type : &ListProxy_Type, data, len, shape, items, call);
}

int LentProxy_Traverse(LentProxyObject *self, visitproc visit, void *arg)
{
    Py_VISIT(self->own);
    Py_VISIT(self->kept);
    Py_VISIT(self->call);
    return 0;
}

int LentProxy_Clear(LentProxyObject *self)
{
    Py_CLEAR(self->own);
    Py_CLEAR(self->kept);
    Py_CLEAR(self->call);
    return 0;
}

int LentProxy_IsGC(PyObject *self)
{
    return 1;
}

void LentProxy_Dealloc(LentProxyObject *self)
{
    PyObject_GC_UnTrack(self);
    Py_TRASHCAN_BEGIN(self, LentProxy_Dealloc)
    LentProxy_Clear(self);
    Py_CLEAR(self->holder);
    Py_TYPE(self)->tp_free((PyObject *) self);
    Py_TRASHCAN_END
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

SS_SCRUBBED(PyObject *, lent_read, (LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *call), (self, offset, slot, call))
{
    if (slot->shape && self->kept)
    {
        PyObject *key = PyLong_FromSize_t(offset), *value = NULL;
        if (key && PyDict_GetItemRef(self->kept, key, &value) == 0)
            PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
        Py_XDECREF(key);
        return value;
    }
    char *address = (char *) self->p_base.p_ptr + offset;
    if (!self->p_base.p_ptr)
    {
        PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
        return NULL;
    }
    if (slot->shape && !slot->pointer) return lent_struct(address, slot->shape, call);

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
    return pointer ? lent_struct(pointer, slot->shape, call) : Py_NewRef(Py_None);
}

PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    return lent_read(self, offset, slot, self->call);
}

PyObject *LentProxy_Peek(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    return lent_read(self, offset, slot, NULL);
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
