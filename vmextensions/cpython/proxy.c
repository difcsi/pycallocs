#include "foreign_library.h"
#include <pointer_slots.h>
#include <dlfcn.h>

// Function prototype usually found in liballocs_private.h (see address_proxy.c).
void __notify_ptr_write(const void **dest, const void *val);

#if PY_VERSION_HEX < 0x030D0000
#error "pycallocs needs Python >= 3.13 (PyDict_Pop)"
#endif

// FIXME: Use more efficient representation than PyDict
static PyObject *proxy_dict; // Weak reference over values (using PyLong to store refs)
static PyObject *proxy_pointing_addr_dict; // Strong refs over values

// Defer-free window (see Proxy_BeginDeferFrees in foreign_library.h). While
// proxy_defer_depth > 0, proxy_delref parks the proxy whose last reference it is
// about to drop onto proxy_deferred_list, keeping it (and its foreign chunk) alive
// until the outermost foreign call returns. The list is created lazily on first
// park and dropped (releasing all parked proxies) when the depth returns to 0.
static int proxy_defer_depth = 0;
static PyObject *proxy_deferred_list = NULL;

void Proxy_BeginDeferFrees(void)
{
    ++proxy_defer_depth;
}

void Proxy_EndDeferFrees(void)
{
    if (--proxy_defer_depth == 0 && proxy_deferred_list)
    {
        PyObject *parked = proxy_deferred_list;
        proxy_deferred_list = NULL;
        Py_DECREF(parked); // drops every parked proxy; any not re-adopted now dies
    }
}


// Get's the Proxjy object for a given addresslike.
// Returns NULL if no proxy is registered for that addresslike.
static ProxyObject *lookup_proxydict(const void *addrlike)
{
    PyObject *key = PyLong_FromVoidPtr((void *) addrlike);
    PyObject *proxy_ptr = PyDict_GetItem(proxy_dict, key);
    Py_DECREF(key);
    if (!proxy_ptr) return NULL;
    return PyLong_AsVoidPtr(proxy_ptr);
}

// `from` is the proxy's own p_ptr, or an ss_slot_key().
void Proxy_AddRefTo(ProxyObject *target_proxy, const void **from)
{
    PyObject *from_key = PyLong_FromVoidPtr(from);
    assert(!PyDict_Contains(proxy_pointing_addr_dict, from_key));
    // This effectively incref target_proxy which is the desired behaviour
    if(PyDict_SetItem(proxy_pointing_addr_dict, from_key, (PyObject *) target_proxy) < 0)
        abort();
    Py_DECREF(from_key);
}

// increase the reference count of a proxy if a pointer to it's pointee is stored somewhere
// FIXME: this is horrendous and not needed under the following assumptions:
// 1. The allocscc compiles the foreign code with alaska
// 2. Target is a handle

// The policy is on handle-backed objects too (ss_hold_handle), but their proxies
// are keyed by handle: a raw address of one that a tracked slot is given finds
// none, and nothing is tracked for it. Alaska's counts keep it for C's slots.
static void proxy_addref(const void *target, const void **from)
{
    ProxyObject *target_proxy = lookup_proxydict(target);
    // We should only be called if a proxy is registered for target.
    // liballocs' GC callbacks operate in raw (translated) address space,
    if (!target_proxy && ss_is_alaska_allocator(alloc_get_allocator((void *) target))) return;
    assert(target_proxy);
    assert(target_proxy->p_ptr == target);

    Proxy_AddRefTo(target_proxy, ss_slot_key(from));
}

// `from` as for Proxy_AddRefTo.
static void drop_ref(const void *target, const void **from)
{
    /* We can ignore the target and just delete the entry in
     * proxy_pointing_addr_dict. */

    PyObject *from_key = PyLong_FromVoidPtr(from);

#ifndef NDEBUG
    // Sanity check to be sure that we are effectively deleting what we think
    if (target && PyDict_Contains(proxy_pointing_addr_dict, from_key) == 1)
    {
        ProxyObject *proxy =
            (ProxyObject *) PyDict_GetItem(proxy_pointing_addr_dict, from_key);
        assert(proxy->p_ptr == target);
    }
#endif

    /* We can observe spurious calls from inexistant location.
     * Just ignore them => No check for existing key
     * Deleting the item from dict decref the proxy object and can trigger
     * deletion. */
    // Inside a foreign-call defer window, park the proxy this slot points at so the
    // pop below doesn't free it mid-call -- the callee may be returning it.
    if (proxy_defer_depth > 0)
    {
        PyObject *parked = PyDict_GetItem(proxy_pointing_addr_dict, from_key); // borrowed
        if (parked)
        {
            // List allocation can fail and set an error; keep the caller's pending
            // exception out of its way.
            PyObject *ptype, *pvalue, *ptraceback;
            PyErr_Fetch(&ptype, &pvalue, &ptraceback);
            if (!proxy_deferred_list) proxy_deferred_list = PyList_New(0);
            if (!proxy_deferred_list || PyList_Append(proxy_deferred_list, parked) < 0)
                PyErr_Clear();
            PyErr_Restore(ptype, pvalue, ptraceback);
        }
    }
    // PyDict_Pop (Python 3.13+) on an absent key just returns 0: no KeyError is raised, so
    // nothing needs saving.  Only dropping the popped value (which may free
    // the proxy and run arbitrary code) can disturb the caller's pending exception.
    PyObject *popped = NULL;
    int r = PyDict_Pop(proxy_pointing_addr_dict, from_key, &popped);
    if (r < 0)
    {
        // Unreachable for PyLong keys in this private dict (hashing and
        // comparing ints cannot fail); cleared defensively.
        PyErr_Clear();
    }
    else if (r > 0)
    {
        PyObject *type, *value, *traceback;
        PyErr_Fetch(&type, &value, &traceback); // Save the current exception
        Py_DECREF(popped);
        PyErr_Restore(type, value, traceback);
    }
    Py_DECREF(from_key);
}

static void proxy_delref(const void *target, const void **from)
{
    drop_ref(target, ss_slot_key(from));
}

static int proxy_gc_policy_id = -1;

int Proxy_InitGCPolicy(void)
{
    if (proxy_gc_policy_id < 0)
    {
        proxy_gc_policy_id = __liballocs_register_gc_policy(proxy_addref, proxy_delref);
        if (proxy_gc_policy_id < 0)
        {
            PyErr_SetString(PyExc_ImportError, "liballocs has no lifetime policy left for Python proxies: "
                "at most 3 runtimes can register one in a process");
            return -1;
        }
    }
    if (!proxy_dict && !(proxy_dict = PyDict_New())) return -1;
    if (!proxy_pointing_addr_dict && !(proxy_pointing_addr_dict = PyDict_New())) return -1;
    return 0;
}

// Registers a proxy at its allocation's base into the proxy dict.
static void register_base(ProxyObject *proxy)
{
    // Keyed by base handle when p_ptr is an Alaska handle (relocation-stable), raw
    // base otherwise (
    PyObject *proxy_key = PyLong_FromVoidPtr(proxy->p_ptr);
    assert(!PyDict_Contains(proxy_dict, proxy_key));

    // Not a query-found base unless Proxy_GetOrCreateBase says so after this.
    proxy->p_query_base = 0;
    proxy->p_untyped = 0;
    proxy->p_made = 0;

    // proxy_dict must only have a 'weak' reference
    // So use a PyLong for storing it instead of storing the object
    PyObject *proxy_ptr = PyLong_FromVoidPtr(proxy);
    PyDict_SetItem(proxy_dict, proxy_key, proxy_ptr);
    Py_DECREF(proxy_ptr);
    Py_DECREF(proxy_key);

    // Python's interest in the pointee: the liballocs lifetime policy, on a
    // handle-backed object (from Alaska-transformed code) as on a raw one, with
    // what more a handle needs (ss_hold_handle). ss_is_handle() compiles to 0
    // without SS_HAVE_ALASKA, so only the raw branch exists there.
    if (ss_is_handle(proxy->p_ptr))
        ss_hold_handle(proxy->p_ptr, proxy_gc_policy_id);
    else
        __liballocs_attach_lifetime_policy(proxy_gc_policy_id, ss_translate(proxy->p_ptr));
    // Start tracking the object with the cycle GC
    if (PyType_IS_GC(Py_TYPE(proxy))) PyObject_GC_Track(proxy);
}

// Registers a proxy into the proxy dict to keep it alive.
void Proxy_Register_To_Dict(ProxyObject *proxy)
{
    // Only an allocation's base proxy holds it: one per allocation, at its base.
    // Memory without lifetime inserts (a closure's trampoline) is not checked.
    void *raw = ss_translate(proxy->p_ptr);
    struct allocator *allocator = NULL;
    const void *alloc_start = NULL;
    struct liballocs_err *err = __liballocs_get_alloc_info(raw, &allocator,
            &alloc_start, NULL, NULL, NULL);
    bool at_base = (err && err != &__liballocs_err_unrecognised_alloc_site)
            || !SS_ALLOCATOR_HAS_LIFETIMES(allocator) || alloc_start == raw;
    assert(at_base);
    if (at_base) register_base(proxy);
}

// The handles in the pointer slots of `region`, once per slot (members of a union
// share theirs), in a PyMem array of *n; NULL if there are none.
static void **handles_in(void *region, const struct uniqtype *t, size_t *n)
{
    *n = 0;
    if (!ss_libalaska_is_present() || !ss_type_has_pointer(t)) return NULL;
    size_t nwords = UNIQTYPE_SIZE_IN_BYTES(t) / sizeof (void *);
    void **words = region, **handles = NULL;
    for (size_t i = 0; i < nwords; ++i)
    {
        if (!ss_is_handle(words[i]) || !ss_type_pointer_at(t, i * sizeof (void *))) continue;
        if (!handles && !(handles = PyMem_New(void *, nwords - i))) abort();
        handles[(*n)++] = words[i];
    }
    return handles;
}

void Proxy_HoldCopied(void *region, const struct uniqtype *t)
{
    if (!ss_type_has_pointer(t)) return;
    size_t nwords = UNIQTYPE_SIZE_IN_BYTES(t) / sizeof (void *);
    const void **slots = region;
    for (size_t i = 0; i < nwords; ++i)
    {
        if (!slots[i] || !ss_type_pointer_at(t, i * sizeof (void *))) continue;
        // As addrproxy_storeinto: a handle by Alaska's count, another pointer by
        // liballocs' policies.
        ss_inc_refcount((void *) slots[i]);
        __notify_ptr_write(&slots[i], slots[i]);
    }
}

int Proxy_StoreNew(PyObject *value, void *dest, ForeignTypeObject *type)
{
    int r = type->ft_storeinto(value, dest, type);
    if (r == 0 && UNIQTYPE_KIND(type->ft_type) == COMPOSITE) Proxy_HoldCopied(dest, type->ft_type);
    return r;
}

// Lets go of memory from totally_malloc. If that frees it, the counts of the
// handles in it go too, as Alaska drops those in an object of its own.
static void release_made(void *mem)
{
    struct uniqtype *t = ss_alloc_get_type(mem);
    size_t n = 0;
    void **handles = t ? handles_in(mem, t, &n) : NULL;
    __liballocs_detach_lifetime_policy(proxy_gc_policy_id, mem);
    if (n && ss_alloc_get_base(mem) != mem)
        for (size_t i = 0; i < n; ++i) ss_dec_refcount(handles[i]);
    PyMem_Free(handles);
}

// Does nothing if obj has not been registered before
// Call free on the underlying foreign object if we are the last lifetime policy
void Proxy_Unregister_From_Dict(ProxyObject *proxy)
{
    PyObject *proxy_key = PyLong_FromVoidPtr(proxy->p_ptr);
    PyObject *proxy_ptr = PyDict_GetItem(proxy_dict, proxy_key);
    if (proxy_ptr && PyLong_AsVoidPtr(proxy_ptr) == proxy)
    {
        // Stop tracking the object with the cycle GC
        if (PyType_IS_GC(Py_TYPE(proxy))) PyObject_GC_UnTrack(proxy);
        // Mirror of Proxy_Register_To_Dict.
        if (ss_is_handle(proxy->p_ptr))
            ss_release_handle(proxy->p_ptr, proxy_gc_policy_id);
        else if (ss_libalaska_is_present() && proxy->p_made)
            release_made(proxy->p_ptr);
        else
            __liballocs_detach_lifetime_policy(proxy_gc_policy_id, ss_translate(proxy->p_ptr));
        PyDict_DelItem(proxy_dict, proxy_key);
    }
    Py_DECREF(proxy_key);
}

// After a pointer `val` (taken from proxy `valobj`) has been written into the C
// slot at `dest` and __notify_ptr_write has run, make sure `valobj` is kept alive
// for as long as that slot references it -- even when liballocs cannot track the
// value's lifetime. The motivating case is libffi closures: their code pointer
// lives in mmap'd executable memory (from ffi_closure_alloc), which has no
// liballocs lifetime insert, so __notify_ptr_write's GC addref is a silent no-op.
// Without this, `cs.fun = closures.void.fun()(cb)` drops the only Python reference
// to the closure right after the store, freeing the trampoline that the struct
// still points at -> calling cs.fun() jumps into freed code (closure_lifetime).
//
// For liballocs-tracked values __notify_ptr_write already recorded a strong ref
// (an entry in proxy_pointing_addr_dict keyed by `dest`); we detect that and skip
// to avoid double-counting. We only retain registered base proxies, so ordinary
// C function pointers (never registered) are left untouched.
void Proxy_RetainStoredPtr(const void **dest, PyObject *valobj, const void *val)
{
    if (!val || !valobj || !PyObject_TypeCheck(valobj, &Proxy_Type)) return;
    ProxyObject *proxy = (ProxyObject *) valobj;
    if (proxy->p_ptr != val) return;

    dest = ss_slot_key(dest);
    PyObject *dest_key = PyLong_FromVoidPtr((void *) dest);
    int already_tracked = PyDict_Contains(proxy_pointing_addr_dict, dest_key);
    Py_DECREF(dest_key);
    if (already_tracked) return; // liballocs' GC policy is already managing this slot

    // Look up by the dict's key convention: base handle under Alaska, raw base
    // otherwise. `val` is the proxy's p_ptr (a handle, or a raw non-handle pointer
    // such as a closure trampoline -- for which the key is the pointer itself).
    if (lookup_proxydict((void *) val) == proxy) Proxy_AddRefTo(proxy, dest);
}

// Under Alaska, a foreign object adopted by pycallocs (e.g. a struct returned from a
// a C library) may already hold pointers to objects pycallocs proxies
// The barrier that would record those edges -- __notify_copy in the copy's
// own (fixture) code -- may be a silent no-op under Alaska, when liballocs cannot type
// a fixture-allocated chunk FIXME: But why?

//  __notify_copy bails with "no type information". The result is a use-after-free: when the original is cleared,
// the only references to the shared children go with it.

// Re-establish those references from a type the *caller* supplies (the address proxy's
// static pointee type, since liballocs itself can't type the chunk), walking it like
// notify_copy_for_type. `region` is the raw (translated) base. Idempotent: handle
// fields just take an Alaska refcount; raw fields skip slots already tracked, so a
// reference __notify_copy did manage to record is never doubled.
void Proxy_AdoptPtrFields(void *region, struct uniqtype *t)
{
    if (UNIQTYPE_IS_POINTER_TYPE(t))
    {
        const void **slot = (const void **) region;
        void *val = (void *) *slot;
        if (!val) return;
        // FIXME: What?
        // Handle pointees are kept alive by Alaska's own refcount;
        // We only need to recover the edges liballocs' lifetime policy would have tracked for raw pointees.
        if (ss_is_handle(val)) return;
        slot = ss_slot_key(slot);
        PyObject *k = PyLong_FromVoidPtr((void *) slot);
        int tracked = PyDict_Contains(proxy_pointing_addr_dict, k);
        Py_DECREF(k);
        if (tracked) return;
        // Only keep registered base proxies alive (mirrors Proxy_RetainStoredPtr).
        ProxyObject *p = lookup_proxydict(val);
        if (p) Proxy_AddRefTo(p, slot);
    }
    else if (UNIQTYPE_IS_ARRAY_TYPE(t))
    {
        struct uniqtype *et = UNIQTYPE_ARRAY_ELEMENT_TYPE(t);
        if (!et) return;
        unsigned long esz = UNIQTYPE_SIZE_IN_BYTES(et);
        unsigned n = UNIQTYPE_ARRAY_LENGTH(t);
        for (unsigned i = 0; i < n; ++i)
            Proxy_AdoptPtrFields((char *) region + i * esz, et);
    }
    else if (UNIQTYPE_IS_COMPOSITE_TYPE(t))
    {
        unsigned nmemb = UNIQTYPE_COMPOSITE_MEMBER_COUNT(t);
        for (unsigned i = 0; i < nmemb; ++i)
            Proxy_AdoptPtrFields((char *) region + t->related[i].un.memb.off,
                                   t->related[i].un.memb.ptr);
    }
}

// Create a base proxy for the foreign object at `addr`
// Return a new reference; NULL with no exception set when there is nothing to
// hold, NULL with one set when the proxy could not be made. Not to be called
// with an exception pending.
static ProxyObject *get_or_create_base(void *addr, bool typed_only)
{
    SS_ASSERT_PINNED(addr); // We expect the caller to have pinned the handle, otherwise the proxy may be invalid

    // Prevent recursion inside ourself
    // A call from inside (a finalizer run while the base proxy is made) gets
    // NULL as if there were nothing to hold.
    static bool creating_base = false;
    if (creating_base) return NULL;

    // A live base proxy this function registered for exactly `addr` is what the
    // query below would lead to: it holds the object's lifetime policy, so the
    // allocation is still the one it was made for, and `addr` is its base
    // (handle), so the base computation below is the identity.
    ProxyObject *proxy = lookup_proxydict(addr);
    if (proxy && proxy->p_query_base && proxy->p_ptr == addr)
    {
        Py_INCREF(proxy);
        return proxy;
    }

    struct allocator *allocator = NULL;
    const void *alloc_start;
    unsigned long alloc_size;
    struct uniqtype *alloc_type = NULL;
    struct liballocs_err* err;
    
    // An allocation liballocs has no type for has a base and a size all the same.
    void *raw = ss_translate(addr);
    err = __liballocs_get_alloc_info(raw, &allocator, &alloc_start, &alloc_size,
            &alloc_type, NULL);
    if ((err && err != &__liballocs_err_unrecognised_alloc_site)
            || !SS_ALLOCATOR_HAS_LIFETIMES(allocator))
    {
        return NULL;
    }
    if (err) alloc_type = NULL;

    // liballocs answers in raw (translated) address space, but the proxy must hold the Alaska *handle* for its base --
    // Recover the base handle from the pointer results
    void *base_handle = (char *)addr - ((char *)raw - (char *)alloc_start);

    // The query runs no Python code, so proxy_dict is as the fast path saw it:
    // when addr is the base, its lookup is already the answer.
    if (base_handle != addr) proxy = lookup_proxydict(base_handle);
    if (proxy)
    {
        Py_INCREF(proxy);
        return proxy;
    }

    // The base proxy is a proxy at the base: the type's own; an array of the
    // type when its reader gives none there (a pointer's follows the pointer,
    // so it is not called); a byte array that only holds when there is no type
    // with a proxy.
    static struct uniqtype *byte_type;
    static bool byte_type_looked_up;
    if (!byte_type_looked_up)
    {
        byte_type_looked_up = true;
        byte_type = dlsym(RTLD_DEFAULT, "__uniqtype____uninterpreted_byte");
        if (!byte_type)
            fprintf(stderr, "pycallocs: liballocs has no __uniqtype____uninterpreted_byte: "
                "memory it has no type for is not kept alive by its proxies. "
                "Fix: run under a liballocs that defines it\n");
    }
    ForeignTypeObject *ftyp = NULL;
    if (alloc_type && !(ftyp = ForeignType_GetOrCreate(alloc_type))) PyErr_Clear();
    bool untyped = !ftyp || !ftyp->ft_proxy_type;
    if (untyped && (typed_only || !byte_type))
    {
        Py_XDECREF(ftyp);
        return NULL;
    }
    // Hand over the query's answer, so that the proxy (an array measuring
    // its length) need not ask liballocs about this allocation again.
    struct base_alloc_info info = {
        .allocator = allocator,
        .start = alloc_start,
        .size = alloc_size,
        .type = alloc_type,
    };
    creating_base = true;
    PyObject *obj = NULL;
    if (!untyped && !UNIQTYPE_IS_POINTER_TYPE(alloc_type))
    {
        obj = ftyp->ft_getfrom_base ? ftyp->ft_getfrom_base(base_handle, ftyp, &info)
            : ftyp->ft_getfrom(base_handle, ftyp);
        if (obj && (!PyObject_TypeCheck(obj, &Proxy_Type)
                || ((ProxyObject *) obj)->p_ptr != base_handle))
            Py_CLEAR(obj);
        else if (!obj) goto fail;
    }
    if (!obj)
    {
        info.type = __liballocs_get_or_create_flexible_array_type(
            untyped ? byte_type : alloc_type);
        ForeignTypeObject *arr = info.type ? ForeignType_GetOrCreate(info.type) : NULL;
        if (arr) obj = arr->ft_getfrom_base(base_handle, arr, &info);
        Py_XDECREF(arr);
    }
fail:
    creating_base = false;
    Py_XDECREF(ftyp);
    if (!obj)
    {
        if (!PyErr_Occurred())
            PyErr_Format(PyExc_SystemError, "cannot make the base proxy of the "
                "allocation at %p", base_handle);
        return NULL;
    }

    proxy = (ProxyObject *) obj;
    assert(proxy->p_ptr == base_handle);
    register_base(proxy);
    proxy->p_query_base = 1;
    proxy->p_untyped = untyped;
    return proxy;
}

ProxyObject *Proxy_GetOrCreateBase(void *addr)
{
    return get_or_create_base(addr, false);
}

// As Proxy_GetOrCreateBase, but makes nothing for memory without a type with a
// proxy (it may still return a byte array made before).
ProxyObject *Proxy_GetOrCreateTypedBase(void *addr)
{
    return get_or_create_base(addr, true);
}

SS_SCRUBBED_VOID(proxy_dealloc, (ProxyObject *self), (self))
{
    Proxy_Unregister_From_Dict(self);

    // Notify deletion of the reference
    drop_ref(NULL, (const void **) &self->p_ptr);
    Py_TYPE(self)->tp_free((PyObject *) self);
}

static int proxy_is_gc(ProxyObject *self)
{
    // Should only be called for GC'd subtypes
    assert(PyType_IS_GC(Py_TYPE(self)));

    // We are GC iff we are a registered base proxy.
    PyObject *proxy_key = PyLong_FromVoidPtr(self->p_ptr);
    PyObject *proxy_ptr = PyDict_GetItem(proxy_dict, proxy_key);
    int res = proxy_ptr && PyLong_AsVoidPtr(proxy_ptr) == self;
    Py_DECREF(proxy_key);
    return res;
}

PyTypeObject Proxy_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.Proxy",
    .tp_doc = "Base type for foreign proxy objects",
    .tp_basicsize = sizeof(ProxyObject),
    .tp_itemsize = 0, // Size of the underlying object
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    .tp_dealloc = (destructor) proxy_dealloc,
    .tp_is_gc = (inquiry) proxy_is_gc,
};

#define PyObject_MaybeGC_New(TYPE, typobj) \
    (PyType_IS_GC(typobj) ? PyObject_GC_New(TYPE, typobj) : PyObject_New(TYPE, typobj))

PyObject *Proxy_GetFrom(void *data, ForeignTypeObject *type)
{
    PyTypeObject *proxy_type = type->ft_proxy_type;

    ProxyObject *base_proxy = Proxy_GetOrCreateBase(data);
    if (!base_proxy && PyErr_Occurred()) return NULL;
    if (base_proxy && Py_TYPE(base_proxy) == type->ft_proxy_type &&
            base_proxy->p_ptr == data)
    {
        // We can reuse the base_proxy as the result
        return (PyObject *) base_proxy;
    }

    ProxyObject *obj = PyObject_MaybeGC_New(ProxyObject, proxy_type);
    if (obj)
    {
        if (base_proxy) Proxy_AddRefTo(base_proxy, (const void **) &obj->p_ptr);
        obj->p_ptr = data;
    }
    Py_XDECREF(base_proxy);
    return (PyObject *) obj;
}

PyObject *Proxy_CopyFrom(void *src, ForeignTypeObject *type)
{
    PyTypeObject *proxy_type = type->ft_proxy_type;
    ProxyObject *obj = PyObject_MaybeGC_New(ProxyObject, proxy_type);
    if (obj)
    {
        obj->p_ptr = totally_malloc(UNIQTYPE_SIZE_IN_BYTES(type->ft_type));
        __liballocs_set_alloc_type(obj->p_ptr, type->ft_type);
        // Should memcpy copy type information ?
        // Re-derive raw backing from the handle(s) for the libc memcpy (not Alaska-
        // instrumented); no-op when already raw / Alaska off.
        memcpy(obj->p_ptr, ss_translate(src), UNIQTYPE_SIZE_IN_BYTES(type->ft_type));
        Proxy_Register_To_Dict(obj);
        obj->p_made = 1;
        Proxy_HoldCopied(obj->p_ptr, type->ft_type);
        totally_free(obj->p_ptr);  // remains kept alive by proxy object
    }
    return (PyObject *) obj;
}

int Proxy_StoreInto(PyObject *obj, void *dest, ForeignTypeObject *type)
{
    PyTypeObject *proxy_type = type->ft_proxy_type;
    if (PyObject_TypeCheck(obj, proxy_type))
    {
        ProxyObject *proxy = (ProxyObject *) obj;
        memcpy(ss_translate(dest), ss_translate(proxy->p_ptr), UNIQTYPE_SIZE_IN_BYTES(type->ft_type));
        return 0;
    }

    // We must try to convert the given object to the requested foreign
    // representation whenever possible
    PyObject *tmpobj = NULL;
    if (type->ft_constructor) tmpobj = type->ft_constructor(obj, NULL, type);
    if (tmpobj)
    {
        ProxyObject *proxy = (ProxyObject *) tmpobj;
        memcpy(ss_translate(dest), ss_translate(proxy->p_ptr), UNIQTYPE_SIZE_IN_BYTES(type->ft_type));
        Py_DECREF(tmpobj);
        return 0;
    }
    else
    {
        if (!PyErr_Occurred())
        {
            PyErr_Format(PyExc_TypeError, "expected value of type %s, got %s",
                proxy_type->tp_name, Py_TYPE(obj)->tp_name);
        }
        return -1;
    }
}

void *Proxy_GetDataPtr(PyObject *obj, ForeignTypeObject *type)
{
    PyTypeObject *proxy_type = type->ft_proxy_type;
    if (!PyObject_TypeCheck(obj, proxy_type)) return NULL;
    return ((ProxyObject *) obj)->p_ptr;
}

int Proxy_ClearRef(PyObject *object, void *arg)
{
    // This function should never be called, instrad Proxy_TraverseRef
    // should detect its address and remove the reference.
    abort();
}

// `data` may be a handle (plus offset).
int Proxy_TraverseRef(void *data, visitproc visit, void *arg, ForeignTypeObject* type)
{
    const void **slot = ss_slot_key(data);
    if (visit == Proxy_ClearRef)
    {
        // Drop the strong ref we hold for this pointer slot...
        drop_ref(NULL, slot);
        // ...and clear the C pointer field itself. Otherwise, when this (garbage)
        // object's chunk is later freed, liballocs' __notify_free would follow the
        // still-populated field to delref the pointee -- but during cyclic-GC
        // teardown that pointee may already have been freed, so get_info() /
        // malloc_usable_size() on it segfaults (gc_struct_cycle). Nulling the slot
        // makes the later free a no-op for it; the delref above already accounts
        // for the dropped reference. Safe because the object is unreachable garbage.
        void **mem = ss_translate(data), *old = *mem;
        *mem = NULL;
        ss_dec_refcount(old);
        return 0;
    }
    // Find the base proxy referenced by the data pointer, if any
    PyObject *key = PyLong_FromVoidPtr(slot);
    PyObject *target_base_proxy = PyDict_GetItem(proxy_pointing_addr_dict, key);
    Py_DECREF(key);
    Py_VISIT(target_base_proxy);
    return 0;
}

// Steals reference to proxytype
ForeignTypeObject *Proxy_NewType(const struct uniqtype *type, PyTypeObject *proxytype)
{
    ForeignTypeObject *ftype = PyObject_New(ForeignTypeObject, &ForeignType_Type);
    ftype->ft_type = type;
    ftype->ft_proxy_type = proxytype;
    ftype->ft_constructor = NULL;
    ftype->ft_getfrom = Proxy_GetFrom;
    ftype->ft_getfrom_base = NULL;
    ftype->ft_copyfrom = Proxy_CopyFrom;
    ftype->ft_storeinto = Proxy_StoreInto;
    ftype->ft_getdataptr = Proxy_GetDataPtr;
    ftype->ft_traverse = NULL;
    return ftype;
}
