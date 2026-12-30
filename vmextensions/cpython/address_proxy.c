#include "foreign_library.h"

typedef struct {
    PyTypeObject tp_base;
    ForeignTypeObject *pointee_type;
} AddressProxyTypeObject;

static PyObject *addrproxytype_new(PyTypeObject *type, PyObject *args, PyObject *kwargs)
{
    PyErr_SetString(PyExc_TypeError, "Cannot directly create foreign address proxy types");
    return NULL;
}

PyTypeObject AddressProxy_Metatype = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.AddressProxyType",
    .tp_doc = "Type for foreign address proxies",
    .tp_base = &PyType_Type,
    .tp_basicsize = sizeof(AddressProxyTypeObject),
    .tp_new = addrproxytype_new,
};

typedef struct {
    ProxyObject p_base;
    Py_ssize_t ap_length;
    // ap_length was measured on an allocation of ap_alloc_size bytes, and is
    // measured again when the allocation's size is not that any more (an
    // in-place realloc). Slices and explicit lengths keep theirs.
    bool ap_follows_alloc;
    unsigned long ap_alloc_size;
} AddressProxyObject;

static void addrproxy_initlength(AddressProxyObject *self, const struct base_alloc_info *info);

SS_SCRUBBED(Py_ssize_t, addrproxy_length, (AddressProxyObject *self), (self))
{
    const void *start;
    unsigned long size;
    if (self->ap_follows_alloc
            && !__liballocs_get_alloc_info(ss_translate(self->p_base.p_ptr),
                NULL, &start, &size, NULL, NULL)
            && size != self->ap_alloc_size)
        addrproxy_initlength(self, NULL);
    return self->ap_length;
}

// index is in range
static PyObject *addrproxy_item_at(AddressProxyObject *self, Py_ssize_t index)
{
    // Handle plus offset, as for a struct's field (compositeproxy_getfield).
    void *item = self->p_base.p_ptr + index * Py_TYPE(self)->tp_itemsize;
    ForeignTypeObject *itemtype = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    return itemtype->ft_getfrom(item, itemtype);
}

SS_SCRUBBED(PyObject *, addrproxy_item, (AddressProxyObject *self, Py_ssize_t index), (self, index))
{
    if (index < 0 || index >= addrproxy_length(self))
    {
        PyErr_SetString(PyExc_IndexError, "address proxy index out of range");
        return NULL;
    }
    return addrproxy_item_at(self, index);
}

static bool addrproxy_to_composite(AddressProxyObject *self)
{
    ForeignTypeObject *pointee = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    return pointee && pointee->ft_proxy_type
        && Py_TYPE(pointee->ft_proxy_type) == &CompositeProxy_Metatype;
}

SS_SCRUBBED(PyObject *, addrproxy_subscript, (AddressProxyObject *self, PyObject *index), (self, index))
{
    if (PyLong_Check(index))
    {
        // Single element
        Py_ssize_t i = PyLong_AsSsize_t(index);
        return addrproxy_item(self, i < 0 ? i + addrproxy_length(self) : i);
    }
    else if (PySlice_Check(index))
    {
        Py_ssize_t start, stop, step;
        if (PySlice_Unpack(index, &start, &stop, &step) < 0) return NULL;
        if (step != 1)
        {
            PyErr_SetString(PyExc_IndexError,
                    "cannot get a slice with custom step on an address proxy");
            return NULL;
        }
        Py_ssize_t len = PySlice_AdjustIndices(addrproxy_length(self), &start, &stop, step);

        // Extend lifetime of the pointed object
        ProxyObject *base_proxy = Proxy_GetOrCreateBase(self->p_base.p_ptr);
        if (!base_proxy && PyErr_Occurred()) return NULL;
        AddressProxyObject *sliceobj = PyObject_GC_New(AddressProxyObject, Py_TYPE(self));
        if (!sliceobj) Py_XDECREF(base_proxy);
        if (sliceobj)
        {
            if (base_proxy)
            {
                Proxy_AddRefTo(base_proxy, (const void **) &sliceobj->p_base.p_ptr);
                Py_DECREF(base_proxy);
            }

            sliceobj->p_base.p_ptr = self->p_base.p_ptr + start * Py_TYPE(self)->tp_itemsize;
            sliceobj->ap_length = len;
            sliceobj->ap_follows_alloc = false;
        }
        return (PyObject *) sliceobj;
    }
    else if (PyUnicode_Check(index) && addrproxy_to_composite(self))
    {
        return CompositeProxy_Subscript(&self->p_base, index);
    }
    else
    {
        PyErr_Format(PyExc_TypeError,
                "address proxy indices must be ints or slices, not %s",
                Py_TYPE(self)->tp_name);
        return NULL;
    }
}

SS_SCRUBBED(int, addrproxy_ass_item, (AddressProxyObject *self, Py_ssize_t index, PyObject *value), (self, index, value))
{
    if (index < 0 || index >= addrproxy_length(self))
    {
        PyErr_SetString(PyExc_IndexError, "address proxy index out of range");
        return -1;
    }
    void *item = ss_translate(self->p_base.p_ptr) + index * Py_TYPE(self)->tp_itemsize;
    ForeignTypeObject *itemtype = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    return itemtype->ft_storeinto(value, item, itemtype);
}

static PySequenceMethods addrproxy_sequencemethods = {
    .sq_length = (lenfunc) addrproxy_length,
    .sq_item = (ssizeargfunc) addrproxy_item,
    .sq_ass_item = (ssizeobjargproc) addrproxy_ass_item,
};

static PySequenceMethods addrproxy_sequencemethods_readonly = {
    .sq_length = (lenfunc) addrproxy_length,
    .sq_item = (ssizeargfunc) addrproxy_item,
};

static int addrproxy_ass_subscript(AddressProxyObject *self, PyObject *index, PyObject *value)
{
    if (PyUnicode_Check(index) && addrproxy_to_composite(self))
        return CompositeProxy_AssSubscript(&self->p_base, index, value);

    PySequenceMethods *seq = Py_TYPE(self)->tp_as_sequence;
    if (!PyIndex_Check(index) || !value || !seq || !seq->sq_ass_item)
    {
        PyErr_Format(PyExc_TypeError, "cannot %s item %R of an address proxy",
            value ? "assign to" : "delete", index);
        return -1;
    }
    Py_ssize_t i = PyNumber_AsSsize_t(index, PyExc_IndexError);
    if (i == -1 && PyErr_Occurred()) return -1;
    return seq->sq_ass_item((PyObject *) self, i < 0 ? i + addrproxy_length(self) : i, value);
}

static PyMappingMethods addrproxy_mappingmethods = {
    .mp_length = (lenfunc) addrproxy_length,
    .mp_subscript = (binaryfunc) addrproxy_subscript,
    .mp_ass_subscript = (objobjargproc) addrproxy_ass_subscript,
};

SS_SCRUBBED(int, addrproxy_init, (AddressProxyObject *self, PyObject *args, PyObject *kwargs), (self, args, kwargs))
{
    unsigned nargs = args ? PyTuple_GET_SIZE(args) : 0;
    if (nargs > 1 || (kwargs && PyDict_Size(kwargs)))
    {
        PyErr_SetString(PyExc_TypeError,
            "AddressProxyObject.__init__ takes zero or one positional argument");
        return -1;
    }

    // Default initialization => zero initialize the underlying array
    if (nargs == 0)
    {
        memset(ss_translate(self->p_base.p_ptr), 0, addrproxy_length(self) * Py_TYPE(self)->tp_itemsize);
        return 0;
    }

    PyObject *arg = PyTuple_GET_ITEM(args, 0);
    PyObject *seqarg = PySequence_Fast(arg, "AddressProxyObject.__init__ argument must be a sequence");
    if (!seqarg) return -1;

    unsigned arglen = PySequence_Fast_GET_SIZE(seqarg);
    Py_ssize_t len = addrproxy_length(self);
    if (arglen > len)
    {
        PyErr_Format(PyExc_ValueError, "Sequence given is too long "
            "to be stored at this address (only %zd items)", len);
        Py_DECREF(seqarg);
        return -1;
    }

    ForeignTypeObject *itemtype = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    unsigned itemsize = Py_TYPE(self)->tp_itemsize;
    for (unsigned i = 0 ; i < arglen ; ++i)
    {
        PyObject *value = PySequence_Fast_GET_ITEM(seqarg, i);
        void *item = ss_translate(self->p_base.p_ptr) + i * itemsize;
        if(itemtype->ft_storeinto(value, item, itemtype) < 0)
        {
            Py_DECREF(seqarg);
            return -1;
        }
    }

    // Zero initialize the rest of the array
    if (len > arglen)
    {
        void *first_uninit_item = ss_translate(self->p_base.p_ptr) + arglen * itemsize;
        memset(first_uninit_item, 0, (len - arglen) * itemsize);
    }

    Py_DECREF(seqarg);
    return 0;
}

SS_SCRUBBED(PyObject *, addrproxy_repr, (AddressProxyObject *self), (self))
{
    PyObject *repr_acc = PyUnicode_New(0, 0);
    Py_ssize_t len = addrproxy_length(self);
    for (int i = 0; i < len; ++i)
    {
        PyObject *item_obj = addrproxy_item_at(self, i);
        PyObject *item_repr = PyObject_Repr(item_obj);
        Py_DECREF(item_obj);
        const char* fmt = i == 0 ? "%U%U" : "%U, %U";
        PyObject *next_repr_acc = PyUnicode_FromFormat(fmt, repr_acc, item_repr);
        Py_DECREF(repr_acc);
        Py_DECREF(item_repr);
        repr_acc = next_repr_acc;
    }

    PyObject *repr = PyUnicode_FromFormat("<[%U]>", repr_acc);
    Py_DECREF(repr_acc);
    return repr;
}

// Special version for native strings
SS_SCRUBBED(PyObject *, addrproxy_str_repr, (AddressProxyObject *self), (self))
{
    PyObject *str_repr = PyUnicode_FromStringAndSize(ss_translate(self->p_base.p_ptr), addrproxy_length(self));
    if (!str_repr)
    {
        PyErr_Clear();
        return addrproxy_repr(self);
    }
    PyObject *repr = PyUnicode_FromFormat("<'%U'>", str_repr);
    Py_DECREF(str_repr);
    return repr;
}

// Compute the length of the pointed array (= 1 for pointer to single cell).
// info, when not NULL, is what Proxy_GetOrCreateBase's query said about the
// allocation starting at self's pointer: the same answer the two queries below
// would get, so they are not made.
static void addrproxy_initlength(AddressProxyObject *self, const struct base_alloc_info *info)
{
    AddressProxyTypeObject *proxy_type = (AddressProxyTypeObject *) Py_TYPE(self);
    self->ap_follows_alloc = false;
    // Defensive: pointee_type is NULL when the pointee's kind has no
    // ForeignType representation (AddressProxy_InitType clears that error and
    // leaves a degraded class). Give such proxies length 0 instead of crashing.
    if (!proxy_type->pointee_type)
    {
        self->ap_length = 0;
        return;
    }
    const struct uniqtype *ptyp = proxy_type->pointee_type->ft_type;

    if (UNIQTYPE_SIZE_IN_BYTES(ptyp) == 0 || !UNIQTYPE_HAS_KNOWN_LENGTH(ptyp))
    {
        self->ap_length = 0;
        return;
    }

    // HACK: minicrunch starts with a liballocs query unless it is handed the
    // allocation info (as it is when info is passed). We *hope* the pointer doesn't move mid query (TODO: pin)
    // after the query completes, minicrunch calculates bounds that are relative to the original pointer.
    // we stash the raw pointer to support reallocations after query complete but before minicrunch return
    void *ptr = ss_translate(self->p_base.p_ptr);
    if (AddressProxy_DebugPrints)
    {
        extern void *alaska_object_base(void *) __attribute__((weak));
        extern unsigned long alaska_object_size(void *) __attribute__((weak));
        extern void *alaska_heap_start(void) __attribute__((weak));
        extern unsigned long alaska_heap_size(void) __attribute__((weak));
        void *hs = &alaska_heap_start ? alaska_heap_start() : NULL;
        unsigned long hz = &alaska_heap_size ? alaska_heap_size() : 0;
        fprintf(stderr, "[PYC] handle=%p raw=%p heap=[%p,+%lx) in_range=%d alaska_base=%p alaska_size=%lu\n",
            self->p_base.p_ptr, ptr, hs, hz,
            (hs && ptr >= hs && (char*)ptr < (char*)hs + hz),
            &alaska_object_base ? alaska_object_base(ptr) : (void*)-1,
            &alaska_object_size ? alaska_object_size(ptr) : 0);
    }
    Bounds bounds = info
            ? __fetch_bounds_from_info(ptr, ptyp, info->start, info->size, info->type)
            : __fetch_bounds_internal(ptr, ptyp);
    unsigned long elem_sz = UNIQTYPE_SIZE_IN_BYTES(ptyp);

    // The extent of an Alaska object, as a fallback for one that liballocs
    // cannot type (no allocation site on record: an uninstrumented caller, or
    // an object the collector has moved), where __fetch_bounds_internal
    // degenerates to its [obj, obj+1) failure sentinel.
    //
    // Asked of liballocs, not of Alaska. Alaska's size is the slot's: rounded
    // up to 16 and ending in liballocs' own 8-byte insert, so an array measured
    // by it has the lifetime-policy mask for its last elements, and a write
    // through the proxy destroys it. liballocs answers with the size that was
    // requested; without a type asked for, an untyped object is not an error.
    void *ab = NULL;
    unsigned long asz = 0;
    bool measured = info;
    if (info)
    {
        // The query below would succeed too (info's query asked for the type
        // as well, so it did not fail), with info's owner, start and size.
        if (ss_is_alaska_allocator(info->allocator))
        {
            ab = (void *) info->start;
            asz = info->size;
        }
        self->ap_alloc_size = info->size;
    }
    else
    {
        struct allocator *owner = NULL;
        const void *start = NULL;
        unsigned long size = 0;
        measured = !__liballocs_get_alloc_info(ptr, &owner, &start, &size, NULL, NULL);
        if (measured && ss_is_alaska_allocator(owner))
        {
            ab = (void *) start;
            asz = size;
        }
        self->ap_alloc_size = size;
    }

    // NB size 0 is a legitimate answer (an empty array), so do not require
    // room for a whole element here -- only reject minicrunch's [obj, obj+1)
    // failure sentinel, which Alaska's own chunk size can contradict.
    bool liballocs_exact = (bounds.base == ptr
            && !(bounds.size == 1 && asz > 1));

    if (liballocs_exact)
    {
        // liballocs knows the allocation (typed, exact size): ptr is the
        // first element of an array
        self->ap_length = bounds.size / elem_sz;
        self->ap_follows_alloc = measured;
    }
    else if (ForeignBaseType_IsChar(ptyp) && elem_sz == 1)
    {
        /* A char-element pointer whose exact extent liballocs could not
         * determine: its length in C is its NUL terminator, not the size of
         * whatever allocation it happens to sit in. Using the allocation size
         * would append the chunk's padding (a string read back with trailing
         * garbage), and using 1 would truncate an interior pointer to a single
         * byte -- both observed on libxml2, whose node names point into the
         * parser's interned string dictionary.
         *
         * The scan is capped by whatever upper bound we do have (Alaska's
         * chunk end, else liballocs' bounds), so it can never read past the
         * containing allocation; with no bound at all we do not guess. */
        unsigned long cap = 0;
        if (ab && asz && (char *) ptr >= (char *) ab
                && (char *) ptr < (char *) ab + asz)
            cap = asz - (unsigned long) ((char *) ptr - (char *) ab);
        else if (bounds.base && bounds.size > 1
                && (char *) ptr >= (char *) bounds.base
                && (char *) ptr < (char *) bounds.base + bounds.size)
            cap = bounds.size - (unsigned long) ((char *) ptr - (char *) bounds.base);

        if (cap)
        {
            unsigned long n = 0;
            while (n < cap && ((const char *) ptr)[n] != '\0') ++n;
            self->ap_length = n;
            self->ap_follows_alloc = measured;
        }
        else self->ap_length = 1;
    }
    else if (ab == ptr && asz >= elem_sz)
    {
        // Fall back to Alaska's chunk bounds
        self->ap_length = asz / elem_sz;
        self->ap_follows_alloc = measured;
    }
    else
    {
        // If ptr is not the base, it is a single element inside a larger array
        self->ap_length = 1;
    }

}

static PyObject *addrproxy_getfrom(void *data, ForeignTypeObject *type)
{
    void *ptr = *(void **) ss_translate(data); // Data is an address to a pointer

    // NULL -> None
    if (!ptr) Py_RETURN_NONE;

    // Try to return directly the base proxy when not breaking the semantics
    // This means we can return something that is not an address proxy if it
    // would be meaningless to do indexing anyway (e.g. because we get
    // something that does not have the exact expected type)
    // As ft_copyfrom, this runs for a callback's arguments and a call's result,
    // maybe after a callback raised: that exception is kept across the query.
    PyObject *pending = PyErr_GetRaisedException();
    ProxyObject *base_proxy = Proxy_GetOrCreateBase(ptr);
    if (!base_proxy && PyErr_Occurred())
    {
        if (pending)
        {
            PyObject *e = PyErr_GetRaisedException();
            PyException_SetContext(e, pending);
            PyErr_SetRaisedException(e);
        }
        return NULL;
    }
    if (pending) PyErr_SetRaisedException(pending);
    if (base_proxy && !base_proxy->p_untyped)
    {
        AddressProxyTypeObject *ptype = (AddressProxyTypeObject *) type->ft_proxy_type;
        if (ptype->pointee_type->ft_type == &__uniqtype__void)
        {
            // We are decoding a pointer to void, always return the base proxy
            // when there is one.
            return (PyObject *) base_proxy;
        }

        // Check if the type of the base proxy is compatible
        PyTypeObject *pointee_ptype = ptype->pointee_type->ft_proxy_type;
        if (pointee_ptype && PyObject_TypeCheck(base_proxy, pointee_ptype))
        {
            // We trust liballocs for returning array base types everywhere it
            // is meaningful.
            // In practice, we observe that it returns arrays including in
            // places where there is always a single value.
            return (PyObject *) base_proxy;
        }

        // A pointer to a block of pointers gives the block's own proxy
        if (Py_TYPE(base_proxy) == type->ft_proxy_type && base_proxy->p_ptr == ptr
                && UNIQTYPE_IS_POINTER_TYPE(ptype->pointee_type->ft_type))
            return (PyObject *) base_proxy;
    }

    AddressProxyObject *obj = PyObject_GC_New(AddressProxyObject, type->ft_proxy_type);
    if (obj)
    {
        // Extend lifetime of the pointed object
        bool untyped = !base_proxy || base_proxy->p_untyped;
        if (base_proxy)
        {
            Proxy_AddRefTo(base_proxy, (const void **) &obj->p_base.p_ptr);
            Py_DECREF(base_proxy);
        }

        obj->p_base.p_ptr = ptr;
        addrproxy_initlength(obj, NULL);

        // An untyped base proxy here means liballocs could not type this pointee -- under
        // Alaska, that is a foreign (e.g. fixture-allocated) chunk whose internal
        // pointer fields never went through a working __notify_copy. 
        // Re-establish those references from the static pointee type so the pointees survive once whatever
        // else points at them is dropped (struct_memcpy_lifetime). Typed pointees
        // are already tracked, so they are not walked.
        if (untyped && ss_libalaska_is_present())
        {
            struct uniqtype *pointee_t =
                ((AddressProxyTypeObject *) type->ft_proxy_type)->pointee_type->ft_type;
            if (pointee_t)
            {
                void *raw = ss_translate(ptr);
                unsigned long sz = UNIQTYPE_SIZE_IN_BYTES(pointee_t);
                for (Py_ssize_t i = 0; sz && i < obj->ap_length; ++i)
                    Proxy_AdoptPtrFields((char *) raw + i * sz, pointee_t);
            }
        }
    }
    return (PyObject *) obj;
}

// Function prototype usually found in liballocs_private.h, or added by the
// trapptrwrites CIL pass. Here we have none of these available.
void __notify_ptr_write(const void **dest, const void *val);

static bool addrproxy_typecheck(PyObject *obj, ForeignTypeObject *type)
{
    AddressProxyTypeObject *proxy_type = (AddressProxyTypeObject *) type->ft_proxy_type;

    // Check if obj is an address proxy object with the exact same pointee type
    if (PyObject_TypeCheck(obj, (PyTypeObject *) proxy_type)) return true;

    // Check if obj is a proxy to the pointee type (or a "parent" object of it)
    PyTypeObject *pointee_proxy = proxy_type->pointee_type->ft_proxy_type;
    if (pointee_proxy && PyObject_TypeCheck(obj, pointee_proxy))
    {
        // Accept everything except arrays (arrays with exact same type are
        // accepted by the first check).
        // FIXME: What we actually want to check is if the data will be used
        // as a pointer to array, not if the argument itself is an array.
        // But we do not have any clue about this (yet).
        PyTypeObject *objtyp = Py_TYPE(obj);
        if (Py_TYPE(objtyp) != &AddressProxy_Metatype) return true;
        if (addrproxy_length((AddressProxyObject *) obj) == 1) return true;
    }

    if (proxy_type->pointee_type->ft_type == &__uniqtype__void)
    {
        // We are a pointer to void: accept anything under a proxy
        if (PyObject_TypeCheck(obj, &Proxy_Type)) return true;
    }

    // Else typecheck has failed
    return false;
}

static int addrproxy_storeinto(PyObject *obj, void *dest, ForeignTypeObject *type)
{
    // None -> NULL
    if (obj == Py_None)
    {
        // Drop whatever the slot held. The two barriers are disjoint and each is a
        // safe no-op outside its domain: ss_dec_refcount acts only on a handle, while
        // __notify_ptr_write's policy lookup ignores handles (a handle sits above
        // MAXIMUM_USER_ADDRESS) and fires only for raw lifetime-policy pointees.
        ss_dec_refcount(*(void **) dest);
        __notify_ptr_write((const void **) dest, NULL);
        *(void **) dest = NULL;
        return 0;
    }

    if (!addrproxy_typecheck(obj, type))
    {
        // TODO: We might want to try to convert the data here but we need to
        // handle stack GC first or things will go horribly wrong.
        PyErr_Format(PyExc_TypeError, "expected reference to object of type %s, got %s",
            UNIQTYPE_NAME(UNIQTYPE_POINTEE_TYPE(type->ft_type)), Py_TYPE(obj)->tp_name);
        return -1;
    }

    void *val = ((ProxyObject *) obj)->p_ptr;
    // Two disjoint write barriers, each a safe no-op outside its domain:
    //  * Handle pointees are kept alive by Alaska's refcount (ss_dec/inc_refcount).
    //    These no-op on NULL / raw pointers, so they are safe on an uninitialised or
    //    scalar slot. The liballocs policy cannot manage handles.
    //  * Raw lifetime-policy pointees are kept alive by __notify_ptr_write (which
    //    delref's the old value and addref's the new one); it ignores handles.
    ss_dec_refcount(*(void **) dest);
    ss_inc_refcount(val);
    __notify_ptr_write((const void **) dest, val);
    *(void **) dest = val;
    // Keep `obj` alive while this slot references it. For raw heap pointees
    // __notify_ptr_write already addref'd via the GC policy (this then no-ops); it
    // also catches values liballocs cannot track, e.g. libffi closure trampolines in
    // mmap'd exec memory (closure_lifetime). Skip it for handles: ss_inc_refcount
    // already owns the reference, and adding a Python strong ref here would never be
    // released (its drop rides on __notify_ptr_write, which ignores handles) -> leak.
    if (!ss_is_handle(val))
        Proxy_RetainStoredPtr((const void **) dest, obj, val);
    return 0;
}

// Lazily cross a plain (non-proxy) Python object into native code where a
// pointer-to-pointee is expected: materialise a fresh, registered proxy over a
// backing object of the pointee type, copied from `obj` (see the thesis figure
// "An Object from Python - Lazily crossing into native"). The backing object is
// a first-class liballocs allocation, so it can itself be passed by reference.
//
// Returns a NEW reference, or NULL. NULL with no Python exception set means the
// pointee is not constructible from a plain object, and the caller should fall
// back to the normal type error; NULL with an exception set means conversion was
// attempted and failed.
ProxyObject *AddressProxy_MaterializePointee(PyObject *obj, ForeignTypeObject *type)
{
    AddressProxyTypeObject *proxy_type = (AddressProxyTypeObject *) type->ft_proxy_type;
    ForeignTypeObject *pointee = proxy_type->pointee_type;
    if (!pointee || !pointee->ft_proxy_type || !pointee->ft_constructor)
    {
        // e.g. pointer-to-base (int *) has no proxy type, pointer-to-pointer
        // (T **) has no constructor: not materialisable from a plain object.
        return NULL;
    }

#ifdef PYCALLOCS_HAVE_SPECIALISE
    // Fast path: a runtime-compiled, specialised PyObject_to_T<pointee> filling a
    // freshly registered proxy. Falls through to the generic converter below on
    // any "unsupported type" outcome.
    PyObject *fast = NULL;
    int rc = Specialise_Convert(obj, pointee, &fast);
    if (rc == 0) return (ProxyObject *) fast; // success (NEW reference)
    if (rc < 0) return NULL;                   // conversion attempted and failed
    // rc > 0 => unsupported by the fast path: fall back to the generic converter.
#endif

    // Default: ask the pointee's foreign type to build a backing object from a
    // plain Python object. Convert-mode is a single non-tuple positional arg with
    // NULL kwds; compositeproxy_ctor also accepts a tuple of positional field
    // values or a dict, exactly like the by-value coercion path.
    return (ProxyObject *) pointee->ft_constructor(obj, NULL, pointee);
}

static void *addrproxy_getdataptr(PyObject *obj, ForeignTypeObject *type)
{
    // None -> NULL
    if (obj == Py_None)
    {
        static void *np = 0;
        return &np;
    }

    if (addrproxy_typecheck(obj, type)) return &((ProxyObject *) obj)->p_ptr;

    // A one-element pointer cell (T.ptr(): an array holding a single T*)
    // passed where T* is expected: the argument is the pointer STORED IN the
    // cell, which lives at p_ptr -- so hand libffi p_ptr itself rather than
    // &p_ptr. This lets one cell serve first as the T** out-param of an
    // "open"-style call and then as the resulting T* handle in later calls:
    //   repo = git_repository.ptr()
    //   git_repository_open(repo, path)   # T** out-param
    //   git_commit_lookup(commit, repo, oid)  # T* handle, same object
    if (Py_TYPE(Py_TYPE(obj)) == &AddressProxy_Metatype)
    {
        AddressProxyTypeObject *objtyp = (AddressProxyTypeObject *) Py_TYPE(obj);
        if (objtyp->pointee_type == type
                && addrproxy_length((AddressProxyObject *) obj) == 1)
            return ((ProxyObject *) obj)->p_ptr;
    }

    return NULL;
}

static int addrproxy_traverse_items(AddressProxyObject *self, Py_ssize_t len,
                                    visitproc visit, void *arg)
{
    ForeignTypeObject *elem_type = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    for (int i = 0 ; i < len ; ++i)
    {
        void *item = ss_translate(self->p_base.p_ptr) + i * Py_TYPE(self)->tp_itemsize;
        int vret = elem_type->ft_traverse(item, visit, arg, elem_type);
        if (vret) return vret;
    }
    return 0;
}

static int addrproxy_traverse(AddressProxyObject *self, visitproc visit, void *arg)
{
    ss_join();
    ForeignTypeObject *elem_type = ((AddressProxyTypeObject *) Py_TYPE(self))->pointee_type;
    // Check if the elem type must be traversed
    if (!elem_type->ft_traverse) return 0;
    return addrproxy_traverse_items(self, addrproxy_length(self), visit, arg);
}

static int addrproxy_clear(AddressProxyObject *self)
{
    return addrproxy_traverse(self, Proxy_ClearRef, NULL);
}

ForeignTypeObject *AddressProxy_NewType(const struct uniqtype *type)
{
    const struct uniqtype *pointee_type = type->related[0].un.t.ptr;
    if (!pointee_type) return NULL;

    AddressProxyTypeObject *htype =
        PyObject_GC_NewVar(AddressProxyTypeObject, &AddressProxy_Metatype, 0);
    if (!htype) return NULL;
    htype->pointee_type = NULL; // Will be filled in InitType phase

    htype->tp_base = (PyTypeObject){
        .ob_base = htype->tp_base.ob_base, // <- Keep the object base
        .tp_name = UNIQTYPE_NAME(type),
        .tp_basicsize = sizeof(AddressProxyObject),
        .tp_itemsize = UNIQTYPE_SIZE_IN_BYTES(pointee_type),
        .tp_base = &Proxy_Type,
        .tp_init = (initproc) addrproxy_init,
        .tp_repr = (reprfunc) (ForeignBaseType_IsChar(pointee_type) ?
            addrproxy_str_repr : addrproxy_repr),
        .tp_traverse = (traverseproc) addrproxy_traverse,
        .tp_clear = (inquiry) addrproxy_clear,
        .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
        .tp_as_mapping = &addrproxy_mappingmethods,
    };

    ForeignTypeObject *ftype = PyObject_New(ForeignTypeObject, &ForeignType_Type);
    if (ftype)
    {
        ftype->ft_type = type;
        ftype->ft_proxy_type = (PyTypeObject *) htype;
        // `T.ptr()` / `T.ptr(obj)`: a fresh NULL- (or obj-) initialised
        // one-element pointer cell (a T* slot), passable wherever C expects
        // T** -- the out-parameter idiom for opaque handles, e.g.
        //   repo = git_repository.ptr(); git_repository_open(repo, path)
        // Read the resulting object back out with repo[0].
        ftype->ft_constructor = ForeignType_CellCtorNull;
        ftype->ft_getfrom = addrproxy_getfrom;
        // Not for an ADDRESS-kind base allocation: its length is the
        // pointee's, which the query for the pointer object does not describe.
        ftype->ft_getfrom_base = NULL;
        ftype->ft_copyfrom = addrproxy_getfrom;
        ftype->ft_storeinto = addrproxy_storeinto;
        ftype->ft_getdataptr = addrproxy_getdataptr;
        ftype->ft_traverse = Proxy_TraverseRef;
    }
    else PyObject_GC_Del(htype);
    return ftype;
}

void AddressProxy_InitType(ForeignTypeObject *self, const struct uniqtype *type)
{
    AddressProxyTypeObject *htype = (AddressProxyTypeObject *) self->ft_proxy_type;

    const struct uniqtype *pointee_type = type->related[0].un.t.ptr;
    ForeignTypeObject *pointee_ftype = ForeignType_GetOrCreate(pointee_type);
    htype->pointee_type = pointee_ftype;
    // A pointee whose kind has no ForeignType representation leaves a pending
    // exception from ForeignType_New; swallow it here and keep a degraded
    // (opaque, length-0) proxy class rather than poisoning the caller.
    if (!pointee_ftype) PyErr_Clear();

    if (pointee_ftype)
    {
        if (UNIQTYPE_IS_COMPOSITE_TYPE(pointee_type))
        {
            // Direct access to fields without [0] indirection
            // Say we are a subclass of the pointee type
            htype->tp_base.tp_base = pointee_ftype->ft_proxy_type;
        }

        if (ForeignType_IsTriviallyCopiable(pointee_ftype))
        {
            htype->tp_base.tp_as_sequence = &addrproxy_sequencemethods;
        }
        else
        {
            // Disable silent copy into the array
            htype->tp_base.tp_as_sequence = &addrproxy_sequencemethods_readonly;
        }
    }

    int typready __attribute__((unused)) = PyType_Ready((PyTypeObject *) htype);
    assert(typready == 0);
}


// Proxy for arrays of foreign types.
// The proxy is a Python object that behaves like a sequence of the underlying type.
// It manages the memory and lifetime of the underlying array.
// This ctor is only called when the array is created from Python code, not when it is returned from a foreign function.
static PyObject *arrayproxy_ctor(PyObject *args, PyObject *kwargs, ForeignTypeObject *type)
{
    // There must be exactly one sequence argument used as the array initializer
    // TODO: What about explicitly sized array types ?
    //       It's currently impossible to name them in Python

    unsigned nargs = PyTuple_GET_SIZE(args);
    if (nargs != 1 || (kwargs && PyDict_Size(kwargs)))
    {
        PyErr_SetString(PyExc_TypeError,
            "Array constructor takes exactly one positional argument");
        return NULL;
    }

    PyObject *arg = PyTuple_GET_ITEM(args, 0);
    Py_ssize_t len = PySequence_Size(arg);
    if (len == -1)
    {
        if (PyLong_Check(arg))
        {
            PyErr_Clear();
            len = PyLong_AsSsize_t(arg);
            if (PyErr_Occurred()) return NULL;
            args = NULL;
        }
        else
        {
            PyErr_SetString(PyExc_TypeError,
                "Array constructor argument must be a sized sequence");
            return NULL;
        }
    }
    // ZMHINT: We allocate a new proxy object with the underlying AddressProxyObject type as the binary type 
    // and the ft_proxy_type as the 'type' we tell Python and Python code about
    AddressProxyObject *obj = PyObject_GC_New(AddressProxyObject, type->ft_proxy_type);
    if (obj)
    {
        Py_ssize_t itemsize = type->ft_proxy_type->tp_itemsize;

        if (ForeignBaseType_IsChar(UNIQTYPE_ARRAY_ELEMENT_TYPE(type->ft_type)))
        {
            // Little hack to append a \0 character when copying a string
            obj->p_base.p_ptr = totally_malloc((len + 1) * itemsize);
            memset(obj->p_base.p_ptr + len*itemsize, '\0', itemsize);
        }
        else obj->p_base.p_ptr = totally_malloc(len * itemsize);
        obj->ap_length = len;
        obj->ap_follows_alloc = false;

        __liballocs_set_alloc_type(ss_translate(obj->p_base.p_ptr), 
            __liballocs_get_or_create_array_type(
                UNIQTYPE_ARRAY_ELEMENT_TYPE(type->ft_type), len));

        Proxy_Register_To_Dict((ProxyObject *) obj);

        totally_free(obj->p_base.p_ptr); // remains kept alive by proxy object 
        
        
        if (addrproxy_init(obj, args, kwargs) < 0)
        {
            Py_DECREF(obj);
            return NULL;
        }
    }
    return (PyObject *) obj;
}

// ft_getfrom_base: info (see addrproxy_initlength) measures an unknown length.
static PyObject *arrayproxy_getfrom_base(void *data, ForeignTypeObject *type,
                                         const struct base_alloc_info *info)
{
    AddressProxyObject *obj = (AddressProxyObject *) Proxy_GetFrom(data, type);

    if(obj)
    {
        // If possible take static length information from type
        if (UNIQTYPE_HAS_KNOWN_LENGTH(type->ft_type))
        {
            obj->ap_length = UNIQTYPE_ARRAY_LENGTH(type->ft_type);
            obj->ap_follows_alloc = false;
        }
        else addrproxy_initlength(obj, info);
    }

    return (PyObject *) obj;
}

static PyObject *arrayproxy_getfrom(void *data, ForeignTypeObject *type)
{
    return arrayproxy_getfrom_base(data, type, NULL);
}

static int arrayproxy_storeinto(PyObject *obj, void *dest, ForeignTypeObject *type)
{
    // TODO: Meaningful array copy
    PyErr_SetString(PyExc_TypeError, "Cannot copy full arrays (for now)");
    return -1;
}

static int arrayproxy_traverse(void *data, visitproc visit, void *arg, ForeignTypeObject *type)
{
    // Create a "fake" proxy object on the stack and call addrproxy_traverse
    AddressProxyObject fake_proxy = { {
        PyObject_HEAD_INIT(type->ft_proxy_type)
        .p_ptr = data
    } };

    ForeignTypeObject *elem_type = ((AddressProxyTypeObject *) type->ft_proxy_type)->pointee_type;
    if (!elem_type->ft_traverse) return 0;

    if (UNIQTYPE_HAS_KNOWN_LENGTH(type->ft_type))
    {
        fake_proxy.ap_length = UNIQTYPE_ARRAY_LENGTH(type->ft_type);
    }
    else addrproxy_initlength(&fake_proxy, NULL);

    return addrproxy_traverse_items(&fake_proxy, fake_proxy.ap_length, visit, arg);
}

ForeignTypeObject *ArrayProxy_NewType(const struct uniqtype *type)
{
    ForeignTypeObject *ftype = PyObject_New(ForeignTypeObject, &ForeignType_Type);
    if (ftype)
    {
        ftype->ft_type = type;
        ftype->ft_proxy_type = NULL; // Will be filled in InitType phase
        ftype->ft_constructor = arrayproxy_ctor;
        ftype->ft_getfrom = arrayproxy_getfrom;
        ftype->ft_getfrom_base = arrayproxy_getfrom_base;
        ftype->ft_copyfrom = NULL;
        ftype->ft_storeinto = arrayproxy_storeinto;
        ftype->ft_getdataptr = NULL;
        ftype->ft_traverse = arrayproxy_traverse;
    }
    return ftype;
}

void ArrayProxy_InitType(ForeignTypeObject *self, const struct uniqtype *type)
{
    const struct uniqtype *elem_type = type->related[0].un.t.ptr;
    const struct uniqtype *addr_type = __liballocs_get_or_create_address_type(elem_type);
    ForeignTypeObject *addr_ftype = ForeignType_GetOrCreate(addr_type);
    if(!addr_ftype) return;

    Py_INCREF(addr_ftype->ft_proxy_type);
    self->ft_proxy_type = addr_ftype->ft_proxy_type;
    Py_DECREF(addr_ftype);
}
