#include "lent.h"
#include <dlfcn.h>
#include <dwarf.h>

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
    enum { LENDING, DROPPING, SETTLING, RETURNED } state;
    PyObject *lent; // list; None for one that was dropped
    struct seen { void *data; PyObject *proxy; } *seen; // hash table of borrowed proxies, by where they were
    size_t seen_room, seen_count;                       // lent; of text and bytes only while settling
    PyObject *first; // borrowed: the first struct, list or dict, which often is the only one, and not in seen
    // While settling: what the last ones were kept by, as texts often are side by side
    ProxyObject *holder;
    uintptr_t held;         // where its block starts
    size_t held_size;
    uintptr_t moving_page;  // of memory that cannot stay
    uintptr_t static_page;
    ProxyObject *copies;    // on a block with room for more short copies
    size_t copies_used;
} LentCallObject;

enum { PAGE = 4096, COPIES_SIZE = 4096, SHORT_COPY = 512 };

static void seen_clear(LentCallObject *call)
{
    PyMem_Free(call->seen);
    call->seen = NULL;
    call->seen_room = call->seen_count = 0;
}

static int call_traverse(LentCallObject *self, visitproc visit, void *arg)
{
    Py_VISIT(self->lent);
    return 0;
}

static int call_clear(LentCallObject *self)
{
    seen_clear(self);
    self->first = NULL;
    Py_CLEAR(self->lent);
    Py_CLEAR(self->holder);
    Py_CLEAR(self->copies);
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
    call->lent = call->first = NULL;
    call->seen = NULL;
    call->seen_room = call->seen_count = 0;
    call->holder = call->copies = NULL;
    call->moving_page = call->static_page = 0;
    PyObject_GC_Track(call);
    return (PyObject *) call;
}

bool Lent_IsStatic(void *data)
{
    Dl_info info;
    return !ss_is_handle(data) && dladdr(data, &info);
}

bool Lent_CanStay(void *data)
{
    return ss_is_handle(data) || Lent_IsStatic(data) || SS_ALLOCATOR_HAS_LIFETIMES(ss_alloc_get_allocator(data));
}

static uintptr_t page_of(void *data)
{
    return (uintptr_t) data / PAGE;
}

// A copy in the block of short ones, or in one of its own. NULL with an exception
static void *copy_data(LentCallObject *call, void *data, size_t size, ProxyObject **holder)
{
    const bool is_short = size <= SHORT_COPY;
    if (!is_short || !call->copies || call->copies_used + size > COPIES_SIZE)
    {
        void *block = totally_malloc(is_short ? COPIES_SIZE : size);
        if (!block) return PyErr_NoMemory();
        *holder = Proxy_GetOrCreateBase(block);
        if (!*holder)
        {
            free(block);
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_RuntimeError, "cannot keep a copy of C's memory");
            return NULL;
        }
        totally_free(block); // the holder has it
        if (is_short)
        {
            Py_XSETREF(call->copies, (ProxyObject *) Py_NewRef(*holder));
            call->copies_used = 0;
        }
    }
    else *holder = (ProxyObject *) Py_NewRef(call->copies);
    char *copy = is_short ? (char *) call->copies->p_ptr + call->copies_used : (*holder)->p_ptr;
    if (is_short) call->copies_used += (size + 15) & ~(size_t) 15;
    struct ss_access access;
    memcpy(copy, ss_begin_access(&access, data), size);
    ss_end_access(&access);
    return copy;
}

// Has memory outlive the call where it is, or else a copy, which data is then
static int keep(LentCallObject *call, void **data, size_t size, ProxyObject **holder)
{
    if (*holder || !*data || !size || page_of(*data) == call->static_page) return 0;
    if (call->holder && (uintptr_t) *data - call->held < call->held_size)
    {
        *holder = (ProxyObject *) Py_NewRef(call->holder);
        return 0;
    }
    if (page_of(*data) != call->moving_page)
    {
        if (Lent_IsStatic(*data))
        {
            call->static_page = page_of(*data);
            return 0;
        }
        *holder = Proxy_GetOrCreateBase(*data);
        if (*holder)
        {
            Py_XSETREF(call->holder, (ProxyObject *) Py_NewRef(*holder));
            call->held = (uintptr_t) (*holder)->p_ptr;
            call->held_size = ss_alloc_get_size((*holder)->p_ptr);
            return 0;
        }
        if (PyErr_Occurred()) return -1;
        call->moving_page = page_of(*data);
    }
    void *copy = copy_data(call, *data, size, holder);
    if (!copy) return -1;
    *data = copy;
    return 0;
}

static bool is_data(PyObject *proxy)
{
    return Py_IS_TYPE(proxy, &TextProxy_Type) || Py_IS_TYPE(proxy, &BytesProxy_Type);
}

// Of texts and bytes
static const void *what_is(PyObject *proxy)
{
    static const char utf8;
    return ((DataProxyObject *) proxy)->utf8 ? (void *) &utf8 : Py_TYPE(proxy);
}

// Structs, lists and dicts are told apart by where they are, as two empty ones have the same items
static bool is_same(const struct seen *entry, void *address, void *data, const void *what, size_t len, bool readonly)
{
    if (entry->data != data) return false;
    if (is_data(entry->proxy)) return what == what_is(entry->proxy) && ((DataProxyObject *) entry->proxy)->len == len;
    const LentProxyObject *lent = (LentProxyObject *) entry->proxy;
    return lent->address == address && lent->shape == what && lent->len == len && lent->readonly == readonly;
}

// Where it is, or is to go
static struct seen *seen_slot(LentCallObject *call, void *address, void *data, const void *what, size_t len, bool readonly)
{
    size_t at = ((uintptr_t) data ^ (uintptr_t) address << 1 ^ (uintptr_t) what << 3 ^ len) * 0x9e3779b97f4a7c15u >> 20;
    for (;; ++at)
    {
        struct seen *entry = &call->seen[at & (call->seen_room - 1)];
        if (!entry->proxy || is_same(entry, address, data, what, len, readonly)) return entry;
    }
}

static void seen_put(LentCallObject *call, void *data, PyObject *proxy)
{
    const LentProxyObject *lent = (LentProxyObject *) proxy;
    struct seen *entry = is_data(proxy) ? seen_slot(call, NULL, data, what_is(proxy), ((DataProxyObject *) proxy)->len, false)
        : seen_slot(call, lent->address, data, lent->shape, lent->len, lent->readonly);
    if (!entry->proxy) call->seen_count++;
    *entry = (struct seen) { data, proxy };
}

static int seen_add(LentCallObject *call, PyObject *proxy)
{
    if (4 * (call->seen_count + 1) > 3 * call->seen_room)
    {
        struct seen *old = call->seen;
        const size_t room = call->seen_room ? 4 * call->seen_room : 16, count = call->seen_room;
        struct seen *grown = PyMem_Calloc(room, sizeof *grown);
        if (!grown)
        {
            PyErr_NoMemory();
            return -1;
        }
        call->seen = grown;
        call->seen_room = room;
        call->seen_count = 0;
        for (size_t i = 0; i < count; ++i)
            if (old[i].proxy) seen_put(call, old[i].data, old[i].proxy);
        PyMem_Free(old);
    }
    seen_put(call, ((ProxyObject *) proxy)->p_ptr, proxy);
    return 0;
}

// The proxy that the call has for this already, or NULL
static PyObject *seen_find(LentCallObject *call, void *address, void *data, const void *what, size_t len, bool readonly)
{
    return call->seen ? Py_XNewRef(seen_slot(call, address, data, what, len, readonly)->proxy) : NULL;
}

// A number is read again whenever it is asked for; anything else a slot has is kept.
// What cannot be read is marked by the type of calls, which no slot has.
static PyObject *keep_slot(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    PyObject *value = LentProxy_Read(self, offset, slot);
    if (!value)
    {
        PyErr_Clear();
        return Py_NewRef((PyObject *) &LentCall_Type);
    }
    if (PyLong_Check(value) || PyFloat_Check(value)) Py_CLEAR(value);
    return value;
}

static size_t item_count(const LentProxyObject *self)
{
    return self->shape->kind == LINKPY_MEMBERS ? 1 : self->len;
}

static size_t item_size(const LentProxyObject *self)
{
    return self->shape->kind == LINKPY_MEMBERS ? self->shape->size : self->shape->item_size;
}

static int settle(LentCallObject *call, PyObject *proxy)
{
    if (is_data(proxy))
    {
        DataProxyObject *data = (DataProxyObject *) proxy;
        return keep(call, &data->p_base.p_ptr, data->len, &data->holder);
    }
    LentProxyObject *self = (LentProxyObject *) proxy;
    if (self->kept) return 0;
    const size_t items = item_count(self), size = item_size(self), slots = self->shape->slot_count;
    PyObject **kept = PyMem_Calloc(items * slots + 1, sizeof *kept);
    if (!kept)
    {
        PyErr_NoMemory();
        return -1;
    }
    for (size_t i = 0; i < items; ++i)
    {
        if (self->deleted && self->deleted[i]) continue;
        for (size_t j = 0; j < slots; ++j)
            if (self->shape->slots[j].shape)
                kept[i * slots + j] = keep_slot(self, i * size + self->shape->slots[j].offset, &self->shape->slots[j]);
    }
    self->kept = kept;
    return keep(call, &self->p_base.p_ptr, items * size, &self->holder);
}

// Settles all of call->lent, to which each adds what it leads to. One that cannot be
// settled loses its memory, and says so when it is used.
static void settle_all(LentCallObject *call)
{
    call->state = SETTLING;
    for (Py_ssize_t i = 0; i < PyList_GET_SIZE(call->lent); ++i)
    {
        PyObject *proxy = PyList_GET_ITEM(call->lent, i);
        if (proxy != Py_None && seen_add(call, proxy) < 0) PyErr_Clear(); // it is then kept twice
    }
    for (Py_ssize_t i = 0; i < PyList_GET_SIZE(call->lent); ++i)
    {
        PyObject *proxy = Py_NewRef(PyList_GET_ITEM(call->lent, i));
        if (proxy != Py_None && settle(call, proxy) < 0)
        {
            PyErr_FormatUnraisable("Exception ignored while keeping memory that C lent to %T", proxy);
            ((ProxyObject *) proxy)->p_ptr = NULL;
        }
        Py_DECREF(proxy);
    }
    call->state = RETURNED;
    call_clear(call);
}

static bool is_changed(PyObject *proxy)
{
    return Py_IS_TYPE(proxy, &DictProxy_Type) && (((LentProxyObject *) proxy)->own || ((LentProxyObject *) proxy)->deleted);
}

static void lent_end(PyObject *obj)
{
    LentCallObject *call = (LentCallObject *) obj;
    if (call->state != LENDING) return;
    PyObject *pending = PyErr_GetRaisedException();
    bool kept = false;
    // What is dropped may run code that has more lent
    call->state = DROPPING;
    const PyObject *first = call->first;
    call->first = NULL;
    seen_clear(call);
    // In the order they were made: what only a dropped one had is then dropped as well.
    // A dict that Python changed may be in a struct that is kept: only the first is in none.
    for (Py_ssize_t i = 0; call->lent && i < PyList_GET_SIZE(call->lent); ++i)
    {
        PyObject *proxy = PyList_GET_ITEM(call->lent, i);
        if (Py_REFCNT(proxy) != 1) kept = true;
        else if (proxy == first || !is_changed(proxy)) PyList_SetItem(call->lent, i, Py_NewRef(Py_None));
    }
    if (kept) settle_all(call);
    Py_CLEAR(call->lent);
    call->state = RETURNED;
    if (pending) PyErr_SetRaisedException(pending);
}

// Has the call know of a new proxy. Steals it, and returns it, or NULL.
static PyObject *call_add(PyObject *obj, PyObject *proxy)
{
    LentCallObject *call = (LentCallObject *) obj;
    if (!proxy) return NULL;
    if ((!call->lent && !(call->lent = PyList_New(0))) || PyList_Append(call->lent, proxy) < 0) goto fail;
    if (call->state == LENDING && !is_data(proxy) && !call->first) call->first = proxy;
    else if (call->state == SETTLING || (call->state == LENDING && !is_data(proxy)))
    {
        if (seen_add(call, proxy) < 0) goto fail;
    }
    else if (call->state == RETURNED) settle_all(call);
    return proxy;
fail:
    Py_DECREF(proxy);
    return NULL;
}

SS_SCRUBBED(PyObject *, lent_data, (void *data, size_t len, enum linkpy_kind kind, int flags, PyObject *call), (data, len, kind, flags, call))
{
    PyTypeObject *type = kind == LINKPY_BYTES ? &BytesProxy_Type : &TextProxy_Type;
    if (DataProxy_Check(data, len, 1) < 0) return NULL;
    PyObject *made = DataProxy_New(type, data, len, kind != LINKPY_BYTES || flags & LINKPY_READONLY);
    if (!made) return NULL;
    ((DataProxyObject *) made)->utf8 = kind == LINKPY_UTF8;
    PyObject *known = ((LentCallObject *) call)->state == SETTLING
        ? seen_find((LentCallObject *) call, NULL, data, what_is(made), len, false) : NULL;
    if (!known) return call_add(call, made);
    Py_DECREF(made);
    return known;
}

static PyObject *new_lent(PyTypeObject *type, void *address, void *data, size_t len, const struct linkpy_shape *shape,
    const struct uniqtype *uniqtype, bool readonly, PyObject *call)
{
    const LentProxyObject *first = (LentProxyObject *) ((LentCallObject *) call)->first;
    if (first && first->address == address && first->p_base.p_ptr == data && first->shape == shape
        && first->len == len && first->readonly == readonly) return Py_NewRef((PyObject *) first);
    PyObject *proxy = seen_find((LentCallObject *) call, address, data, shape, len, readonly);
    if (proxy) return proxy;
    LentProxyObject *self = PyObject_GC_New(LentProxyObject, type);
    if (!self) return NULL;
    self->p_base.p_ptr = data;
    self->len = len;
    self->address = address;
    self->shape = shape;
    self->type = uniqtype;
    self->call = Py_NewRef(call);
    self->readonly = readonly;
    self->own = NULL;
    self->kept = NULL;
    self->holder = NULL;
    self->deleted = NULL;
    self->changes = 0;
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

// A negative one becomes one that is refused for its size
static size_t read_length(const void *from, int size)
{
    switch (size)
    {
        case 1: return *(const uint8_t *) from;
        case 2: return *(const uint16_t *) from;
        case 4: return *(const uint32_t *) from;
        case -1: return *(const int8_t *) from;
        case -2: return *(const int16_t *) from;
        case -4: return *(const int32_t *) from;
        default: return *(const size_t *) from;
    }
}

SS_SCRUBBED(PyObject *, lent_struct, (void *address, const struct linkpy_shape *shape, int flags, PyObject *call), (address, shape, flags, call))
{
    const struct uniqtype *type = NULL;
    if (shape->type && !(type = shape_type(shape))) return NULL;
    if (shape->kind == LINKPY_VALUE) return shape->value(address, flags, call);
    if (shape->kind == LINKPY_MEMBERS)
        return new_lent(&MembersProxy_Type, address, address, 0, shape, type, flags & LINKPY_READONLY, call);

    struct ss_access access;
    char *raw = ss_begin_access(&access, address);
    void *data;
    memcpy(&data, raw + shape->data, sizeof data);
    const size_t len = read_length(raw + shape->len, shape->len_size);
    ss_end_access(&access);
    if (shape->kind == LINKPY_TEXT || shape->kind == LINKPY_UTF8 || shape->kind == LINKPY_BYTES)
        return lent_data(data, len, shape->kind, shape->flags, call);

    const struct uniqtype *items = type ? type_at(type, shape->data) : NULL;
    items = items ? UNIQTYPE_POINTEE_TYPE(items) : NULL;
    if (type && (!items || UNIQTYPE_SIZE_IN_BYTES(items) != shape->item_size))
    {
        PyErr_Format(PyExc_ValueError, "liballocs has other items in 'struct %s'", shape->type);
        return NULL;
    }
    if (DataProxy_Check(data, len, shape->item_size) < 0) return NULL;
    return new_lent(shape->kind == LINKPY_DICT ? &DictProxy_Type : &ListProxy_Type, address, data, len, shape, items,
        shape->flags & LINKPY_READONLY, call);
}

int LentProxy_Traverse(LentProxyObject *self, visitproc visit, void *arg)
{
    Py_VISIT(self->own);
    for (size_t i = 0; self->kept && i < item_count(self) * self->shape->slot_count; ++i) Py_VISIT(self->kept[i]);
    Py_VISIT(self->call);
    return 0;
}

int LentProxy_Clear(LentProxyObject *self)
{
    Py_CLEAR(self->own);
    PyObject **kept = self->kept;
    self->kept = NULL;
    for (size_t i = 0; kept && i < item_count(self) * self->shape->slot_count; ++i) Py_XDECREF(kept[i]);
    PyMem_Free(kept);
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
    PyMem_Free(self->deleted);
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

// Other proxies have a char as bytes; LinkPy has it as a number
static bool is_char(const struct uniqtype *type, bool *is_signed)
{
    if (!UNIQTYPE_IS_BASE_TYPE(type)) return false;
    *is_signed = type->un.base.enc == DW_ATE_signed_char;
    return *is_signed || type->un.base.enc == DW_ATE_unsigned_char;
}

static bool is_gone(LentProxyObject *self)
{
    if (self->p_base.p_ptr) return false;
    PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
    return true;
}

PyObject *LentProxy_Kept(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    PyObject *value = self->kept[offset / item_size(self) * self->shape->slot_count + (slot - self->shape->slots)];
    if (value != (PyObject *) &LentCall_Type) return value;
    PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
    return NULL;
}

SS_SCRUBBED(PyObject *, lent_read, (LentProxyObject *self, size_t offset, const struct linkpy_slot *slot), (self, offset, slot))
{
    if (slot->shape && self->kept)
    {
        PyObject *value = LentProxy_Kept(self, offset, slot);
        if (value || PyErr_Occurred()) return Py_XNewRef(value);
    }
    ForeignTypeObject *ftype = NULL;
    if (!slot->shape && !(ftype = number_type(self, offset))) return NULL;
    if (is_gone(self))
    {
        Py_XDECREF(ftype);
        return NULL;
    }
    char *address = (char *) self->p_base.p_ptr + offset;
    if (slot->shape && !(slot->flags & LINKPY_POINTER))
        return lent_struct(address, slot->shape, self->readonly ? LINKPY_READONLY : 0, self->call);

    struct ss_access access;
    void *raw = ss_begin_access(&access, address);
    void *pointer = NULL;
    PyObject *number = NULL;
    bool is_signed;
    if (slot->shape) memcpy(&pointer, raw, sizeof pointer);
    else if (is_char(ftype->ft_type, &is_signed))
        number = PyLong_FromLong(is_signed ? *(signed char *) raw : *(unsigned char *) raw);
    else number = ftype->ft_getfrom(raw, ftype);
    ss_end_access(&access);
    Py_XDECREF(ftype);
    if (!slot->shape) return number;
    return pointer ? lent_struct(pointer, slot->shape, slot->flags & LINKPY_READONLY, self->call) : Py_NewRef(Py_None);
}

PyObject *LentProxy_Read(LentProxyObject *self, size_t offset, const struct linkpy_slot *slot)
{
    return lent_read(self, offset, slot);
}

SS_SCRUBBED(int, lent_write, (LentProxyObject *self, size_t offset, const struct linkpy_slot *slot, PyObject *value), (self, offset, slot, value))
{
    if (slot->shape || self->readonly)
    {
        PyErr_SetString(PyExc_TypeError, slot->shape ? "only numbers in C's memory can be assigned" : "C's memory is constant");
        return -1;
    }
    ForeignTypeObject *ftype = number_type(self, offset);
    if (!ftype) return -1;
    // The conversion may run Python code, in which the call can end: it comes first
    _Alignas(16) char number[32];
    const size_t size = UNIQTYPE_SIZE_IN_BYTES(ftype->ft_type);
    int r = size <= sizeof number ? ftype->ft_storeinto(value, number, ftype) : -1;
    Py_DECREF(ftype);
    if (r < 0 || is_gone(self))
    {
        if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "no number");
        return -1;
    }
    struct ss_access access;
    memcpy(ss_begin_access(&access, (char *) self->p_base.p_ptr + offset), number, size);
    ss_end_access(&access);
    return 0;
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
        obj = (DataProxyObject *) DataProxy_New(&BytesProxy_Type, block, len < 0 ? size : (size_t) len, false);
        if (obj) obj->holder = (ProxyObject *) Py_NewRef(holder);
    }
    Py_XDECREF(holder);
    ss_end_access(&access);
    return (PyObject *) obj;
}

SS_SCRUBBED(PyObject *, lent_hold, (void *block), (block))
{
    struct ss_access access;
    ss_begin_access(&access, block);
    ProxyObject *holder = Proxy_GetOrCreateBase(block);
    ss_end_access(&access);
    if (!holder && !PyErr_Occurred())
        PyErr_Format(PyExc_ValueError, "%p is no block of the heap that can be held", block);
    return (PyObject *) holder;
}

static int lent_data_of(PyObject *object, void **data, size_t *len)
{
    if (!is_data(object)) return LINKPY_NO_DATA;
    DataProxyObject *self = (DataProxyObject *) object;
    *data = self->p_base.p_ptr;
    *len = self->len;
    return (self->holder || !self->len || !*data || Lent_CanStay(*data) ? LINKPY_STAYS : LINKPY_MOVES)
        | (self->utf8 ? LINKPY_IS_UTF8 : 0);
}

static const struct linkpy_proxies linkpy_proxies = {
    .version = LINKPY_PROXIES_VERSION,
    .begin = lent_begin,
    .end = lent_end,
    .lend = lent_struct,
    .lend_data = lent_data,
    .adopt = lent_adopt,
    .hold = lent_hold,
    .data_of = lent_data_of,
};

PyObject *Linkpy_NewCapsule(void)
{
    return PyCapsule_New((void *) &linkpy_proxies, "allocs._linkpy", NULL);
}
