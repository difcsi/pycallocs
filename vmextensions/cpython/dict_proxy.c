#include "lent.h"

// A dict that C lends: an array of keys and values, which is read at each access and
// never changed. The proxy has what Python added or replaced, and marks the items that
// Python deleted. The order is that of a dict: C's keys, each where it first comes,
// with the last value it has; then what Python added.

#define NOT_FOUND ((size_t) -1)

static size_t slot_offset(LentProxyObject *self, size_t i, int which)
{
    return i * self->shape->item_size + self->shape->slots[which].offset;
}

static PyObject *read_item(LentProxyObject *self, size_t i, int which)
{
    return LentProxy_Read(self, slot_offset(self, i, which), &self->shape->slots[which]);
}

// Whether keys are texts that lie in the items, which can be compared in place
static bool has_text_keys(LentProxyObject *self)
{
    const struct linkpy_slot *slot = &self->shape->slots[0];
    return slot->shape && slot->shape->kind == LINKPY_TEXT && !(slot->flags & LINKPY_POINTER);
}

// Whether item i has the key, a str or a text proxy. A text that is gone is no key's.
static bool is_text_key(LentProxyObject *self, size_t i, PyObject *key)
{
    void *data = NULL;
    size_t len = 0;
    if (self->kept)
    {
        DataProxyObject *text = (DataProxyObject *) LentProxy_Kept(self, slot_offset(self, i, 0), &self->shape->slots[0]);
        if (!text) PyErr_Clear();
        if (!text || (!text->p_base.p_ptr && text->len)) return false;
        data = text->p_base.p_ptr;
        len = text->len;
    }
    else
    {
        const struct linkpy_shape *shape = self->shape->slots[0].shape;
        struct ss_access access;
        char *raw = ss_begin_access(&access, (char *) self->p_base.p_ptr + slot_offset(self, i, 0));
        memcpy(&data, raw + shape->data, sizeof data);
        memcpy(&len, raw + shape->len, sizeof len);
        ss_end_access(&access);
    }
    return Text_Equal(data, len, key);
}

// Has dict itself say what is wrong with a key
static int check_hashable(PyObject *key)
{
    if (PyObject_Hash(key) != -1) return 0;
    PyErr_Clear();
    PyObject *empty = PyDict_New();
    int r = empty ? PyDict_Contains(empty, key) : -1;
    Py_XDECREF(empty);
    return r;
}

// The last of the items before end that has the key and is not deleted: 1, 0, or -1
// with an exception
static int find_before(LentProxyObject *self, size_t end, PyObject *key, size_t *found)
{
    *found = NOT_FOUND;
    PyObject *real = NULL;  // keys are compared as Latin-1
    if (Py_IS_TYPE(key, &TextProxy_Type) && ((DataProxyObject *) key)->utf8 && !(key = real = TextProxy_Real(key))) return -1;
    const bool text = PyUnicode_CheckExact(key) || Py_IS_TYPE(key, &TextProxy_Type);
    if (!text && check_hashable(key) < 0) return -1;
    const bool in_place = text && has_text_keys(self);
    int same = 0;
    for (size_t i = end; !same && i-- > 0; )
    {
        if (self->deleted && self->deleted[i]) continue;
        if (in_place) same = is_text_key(self, i, key);
        else
        {
            PyObject *other = read_item(self, i, 0);
            same = other ? PyObject_RichCompareBool(other, key, Py_EQ) : -1;
            Py_XDECREF(other);
        }
        if (same > 0) *found = i;
    }
    Py_XDECREF(real);
    return same;
}

static int find(LentProxyObject *self, PyObject *key, size_t *found)
{
    return find_before(self, self->len, key, found);
}

// A new reference in value if there is one; else as find
static int get(LentProxyObject *self, PyObject *key, PyObject **value)
{
    *value = NULL;
    int r = self->own ? PyDict_GetItemRef(self->own, key, value) : 0;
    if (r) return r;
    size_t i;
    r = find(self, key, &i);
    if (r == 1 && !(*value = read_item(self, i, 1))) return -1;
    return r;
}

static int contains(LentProxyObject *self, PyObject *key)
{
    size_t i;
    int r = self->own ? PyDict_Contains(self->own, key) : 0;
    return r ? r : find(self, key, &i);
}

// The key of item i, if it is not deleted and the first with that key: 1, 0, or -1
static int first_key(LentProxyObject *self, size_t i, PyObject **key)
{
    *key = NULL;
    if (self->deleted && self->deleted[i]) return 0;
    if (!(*key = read_item(self, i, 0))) return -1;
    size_t before;
    int r = find_before(self, i, *key, &before);
    if (r) Py_CLEAR(*key);
    return r < 0 ? -1 : !r;
}

// Keys in order. Of C's items i is the next; of Python's entries pos, as in PyDict_Next.
struct place { size_t i; Py_ssize_t pos; };

// A new reference to the next key and, if value is not NULL, its value: 1, 0, or -1
static int next(LentProxyObject *self, struct place *place, PyObject **key, PyObject **value)
{
    while (place->i < self->len)
    {
        int r = first_key(self, place->i++, key);
        if (r < 0) return -1;
        if (!r) continue;
        if (!value) return 1;
        r = get(self, *key, value);
        if (r != 1) Py_CLEAR(*key);
        return r == 1 ? 1 : r < 0 ? -1 : next(self, place, key, value);
    }
    PyObject *own_key, *own_value;
    while (self->own && PyDict_Next(self->own, &place->pos, &own_key, &own_value))
    {
        size_t i;
        Py_INCREF(own_key);
        Py_INCREF(own_value);
        int r = find(self, own_key, &i);
        if (r == 0)
        {
            *key = own_key;
            if (value) *value = own_value;
            else Py_DECREF(own_value);
            return 1;
        }
        Py_DECREF(own_key);
        Py_DECREF(own_value);
        if (r < 0) return -1;
    }
    return 0;
}

static Py_ssize_t dict_length(LentProxyObject *self)
{
    struct place place = { 0, 0 };
    PyObject *key;
    Py_ssize_t n = 0;
    int r;
    while ((r = next(self, &place, &key, NULL)) == 1)
    {
        Py_DECREF(key);
        ++n;
    }
    return r < 0 ? -1 : n;
}

static int dict_bool(LentProxyObject *self)
{
    if (self->own && PyDict_GET_SIZE(self->own)) return 1;
    for (size_t i = 0; i < self->len; ++i)
        if (!self->deleted || !self->deleted[i]) return 1;
    return 0;
}

// A new real dict with all entries, for an application that asks for one
static PyObject *dict_copy(LentProxyObject *self, PyObject *noargs)
{
    struct place place = { 0, 0 };
    PyObject *copy = PyDict_New(), *key, *value;
    int r = copy ? 1 : -1;
    while (r == 1 && (r = next(self, &place, &key, &value)) == 1)
    {
        if (PyDict_SetItem(copy, key, value) < 0) r = -1;
        Py_DECREF(key);
        Py_DECREF(value);
    }
    if (r < 0) Py_CLEAR(copy);
    return copy;
}

static int set(LentProxyObject *self, PyObject *key, PyObject *value)
{
    int known = contains(self, key);
    if (known < 0 || (!self->own && !(self->own = PyDict_New()))) return -1;
    if (PyDict_SetItem(self->own, key, value) < 0) return -1;
    if (!known) ++self->changes;
    return 0;
}

// 1, or 0 if there is no such key, or -1
static int delete(LentProxyObject *self, PyObject *key)
{
    int known = self->own ? PyDict_Pop(self->own, key, NULL) : 0;
    if (known < 0) return -1;
    size_t i;
    int r;
    while ((r = find(self, key, &i)) == 1)
    {
        if (!self->deleted && !(self->deleted = PyMem_Calloc(self->len, 1)))
        {
            PyErr_NoMemory();
            return -1;
        }
        self->deleted[i] = 1;
        known = 1;
    }
    if (known) ++self->changes;
    return r < 0 ? -1 : known;
}

static int dict_ass_subscript(LentProxyObject *self, PyObject *key, PyObject *value)
{
    if (value) return set(self, key, value);
    int r = delete(self, key);
    if (r == 0) PyErr_SetObject(PyExc_KeyError, key);
    return r == 1 ? 0 : -1;
}

static PyObject *dict_subscript(LentProxyObject *self, PyObject *key)
{
    PyObject *value;
    if (get(self, key, &value) == 0) PyErr_SetObject(PyExc_KeyError, key);
    return value;
}

static bool one_or_two(const char *name, Py_ssize_t nargs)
{
    if (nargs == 1 || nargs == 2) return true;
    PyErr_Format(PyExc_TypeError, nargs < 1 ? "%s expected at least 1 argument, got %zd"
        : "%s expected at most 2 arguments, got %zd", name, nargs);
    return false;
}

static PyObject *dict_get(LentProxyObject *self, PyObject *const *args, Py_ssize_t nargs)
{
    PyObject *value;
    if (!one_or_two("get", nargs)) return NULL;
    if (get(self, args[0], &value) == 0) return Py_NewRef(nargs > 1 ? args[1] : Py_None);
    return value;
}

static PyObject *dict_setdefault(LentProxyObject *self, PyObject *const *args, Py_ssize_t nargs)
{
    PyObject *value;
    if (!one_or_two("setdefault", nargs)) return NULL;
    if (get(self, args[0], &value) != 0) return value;
    value = nargs > 1 ? args[1] : Py_None;
    return set(self, args[0], value) < 0 ? NULL : Py_NewRef(value);
}

static PyObject *dict_pop(LentProxyObject *self, PyObject *const *args, Py_ssize_t nargs)
{
    PyObject *value;
    if (!one_or_two("pop", nargs)) return NULL;
    int r = get(self, args[0], &value);
    if (r == 1 && delete(self, args[0]) < 0) Py_CLEAR(value);
    if (r != 0) return value;
    if (nargs > 1) return Py_NewRef(args[1]);
    PyErr_SetObject(PyExc_KeyError, args[0]);
    return NULL;
}

static PyObject *dict_popitem(LentProxyObject *self, PyObject *noargs)
{
    struct place place = { 0, 0 };
    PyObject *key = NULL, *last = NULL, *value;
    int r;
    while ((r = next(self, &place, &key, NULL)) == 1) Py_XSETREF(last, key);
    if (r == 0 && !last) PyErr_SetString(PyExc_KeyError, "popitem(): dictionary is empty");
    PyObject *item = NULL;
    if (r == 0 && last && get(self, last, &value) == 1)
    {
        item = PyTuple_Pack(2, last, value);
        Py_DECREF(value);
        if (item && delete(self, last) < 0) Py_CLEAR(item);
    }
    Py_XDECREF(last);
    return item;
}

static PyObject *dict_clear_all(LentProxyObject *self, PyObject *noargs)
{
    if (!self->deleted && self->len && !(self->deleted = PyMem_Calloc(self->len, 1))) return PyErr_NoMemory();
    if (self->len) memset(self->deleted, 1, self->len);
    ++self->changes;
    Py_CLEAR(self->own);
    Py_RETURN_NONE;
}

// Of what is given a real dict is made, so that it may be all that dict.update takes
static PyObject *dict_update(LentProxyObject *self, PyObject *args, PyObject *kwargs)
{
    PyObject *given = PyDict_New(), *method = given ? PyObject_GetAttrString(given, "update") : NULL;
    PyObject *done = method ? PyObject_Call(method, args, kwargs) : NULL, *key, *value;
    Py_ssize_t pos = 0;
    int r = done ? 0 : -1;
    while (r == 0 && PyDict_Next(given, &pos, &key, &value)) r = set(self, key, value);
    Py_XDECREF(done);
    Py_XDECREF(method);
    Py_XDECREF(given);
    if (r < 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject *dict_fromkeys(PyObject *self, PyObject *args)
{
    PyObject *method = PyObject_GetAttrString((PyObject *) &PyDict_Type, "fromkeys");
    PyObject *made = method ? PyObject_Call(method, args, NULL) : NULL;
    Py_XDECREF(method);
    return made;
}

// Views on the proxy itself
static PyObject *view(PyObject *self, const char *name)
{
    PyObject *abc = PyImport_ImportModule("collections.abc");
    PyObject *type = abc ? PyObject_GetAttrString(abc, name) : NULL;
    PyObject *made = type ? PyObject_CallOneArg(type, self) : NULL;
    Py_XDECREF(type);
    Py_XDECREF(abc);
    return made;
}

static PyObject *dict_keys(PyObject *self, PyObject *noargs) { return view(self, "KeysView"); }
static PyObject *dict_values(PyObject *self, PyObject *noargs) { return view(self, "ValuesView"); }
static PyObject *dict_items(PyObject *self, PyObject *noargs) { return view(self, "ItemsView"); }

static PyObject *dict_repr(LentProxyObject *self)
{
    int entered = Py_ReprEnter((PyObject *) self);
    if (entered) return entered < 0 ? NULL : PyUnicode_FromString("{...}");
    struct place place = { 0, 0 };
    PyObject *text = PyUnicode_FromString("{"), *key, *value;
    int r = text ? 1 : -1;
    for (bool first = true; r == 1 && (r = next(self, &place, &key, &value)) == 1; first = false)
    {
        PyObject *longer = PyUnicode_FromFormat(first ? "%U%R: %R" : "%U, %R: %R", text, key, value);
        Py_SETREF(text, longer);
        if (!longer) r = -1;
        Py_DECREF(key);
        Py_DECREF(value);
    }
    if (r == 0) Py_SETREF(text, PyUnicode_FromFormat("%U}", text));
    else Py_CLEAR(text);
    Py_ReprLeave((PyObject *) self);
    return text;
}

static bool is_dict(PyObject *obj)
{
    return PyDict_Check(obj) || Py_IS_TYPE(obj, &DictProxy_Type);
}

static PyObject *dict_compare(PyObject *self, PyObject *other, int op)
{
    if (!is_dict(other) || (op != Py_EQ && op != Py_NE)) Py_RETURN_NOTIMPLEMENTED;
    Py_ssize_t a = dict_length((LentProxyObject *) self), b = a < 0 ? -1 : PyObject_Size(other);
    if (b < 0) return NULL;
    struct place place = { 0, 0 };
    PyObject *key, *value, *theirs;
    int same = a == b, r;
    while (same == 1 && (r = next((LentProxyObject *) self, &place, &key, &value)) != 0)
    {
        if (r < 0) return NULL;
        same = PyDict_Check(other) ? PyDict_GetItemRef(other, key, &theirs) : get((LentProxyObject *) other, key, &theirs);
        if (same == 1)
        {
            same = PyObject_RichCompareBool(value, theirs, Py_EQ);
            Py_DECREF(theirs);
        }
        Py_DECREF(key);
        Py_DECREF(value);
    }
    return same < 0 ? NULL : PyBool_FromLong(same == (op == Py_EQ));
}

// Gives a real dict, as dict's own does
static PyObject *dict_or(PyObject *a, PyObject *b)
{
    if (!is_dict(a) || !is_dict(b)) Py_RETURN_NOTIMPLEMENTED;
    a = PyDict_Check(a) ? Py_NewRef(a) : dict_copy((LentProxyObject *) a, NULL);
    b = PyDict_Check(b) ? Py_NewRef(b) : dict_copy((LentProxyObject *) b, NULL);
    PyObject *result = a && b ? PyNumber_Or(a, b) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(b);
    return result;
}

static PyObject *dict_inplace_or(PyObject *self, PyObject *other)
{
    PyObject *args = PyTuple_Pack(1, other);
    PyObject *done = args ? dict_update((LentProxyObject *) self, args, NULL) : NULL;
    Py_XDECREF(args);
    if (!done) return NULL;
    Py_DECREF(done);
    return Py_NewRef(self);
}

typedef struct {
    PyObject_HEAD
    LentProxyObject *dict; // NULL at the end
    struct place place;
    size_t changes; // of the dict when this was made; it stays wrong once it was
} DictIterObject;

static PyObject *dict_iter(LentProxyObject *self)
{
    DictIterObject *iter = PyObject_GC_New(DictIterObject, &DictIter_Type);
    if (!iter) return NULL;
    iter->dict = (LentProxyObject *) Py_NewRef(self);
    iter->place = (struct place) { 0, 0 };
    iter->changes = self->changes;
    PyObject_GC_Track(iter);
    return (PyObject *) iter;
}

static PyObject *iter_next(DictIterObject *self)
{
    PyObject *key = NULL;
    if (!self->dict) return NULL;
    if (self->changes != self->dict->changes)
    {
        self->changes = (size_t) -1;
        PyErr_SetString(PyExc_RuntimeError, "dictionary changed size during iteration");
        return NULL;
    }
    if (next(self->dict, &self->place, &key, NULL) == 0) Py_CLEAR(self->dict);
    return key;
}

static int iter_traverse(DictIterObject *self, visitproc visit, void *arg)
{
    Py_VISIT(self->dict);
    return 0;
}

static int iter_clear(DictIterObject *self)
{
    Py_CLEAR(self->dict);
    return 0;
}

static void iter_dealloc(DictIterObject *self)
{
    PyObject_GC_UnTrack(self);
    Py_XDECREF(self->dict);
    PyObject_GC_Del(self);
}

PyTypeObject DictIter_Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "allocs.DictProxyIterator",
    .tp_basicsize = sizeof(DictIterObject),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION | Py_TPFLAGS_HAVE_GC,
    .tp_dealloc = (destructor) iter_dealloc,
    .tp_traverse = (traverseproc) iter_traverse,
    .tp_clear = (inquiry) iter_clear,
    .tp_iter = PyObject_SelfIter,
    .tp_iternext = (iternextfunc) iter_next,
};

static PyObject *dict_reversed(LentProxyObject *self, PyObject *noargs)
{
    PyObject *keys = PySequence_List((PyObject *) self);
    PyObject *iter = keys ? PyObject_CallMethod(keys, "__reversed__", NULL) : NULL;
    Py_XDECREF(keys);
    return iter;
}

static PyObject *dict_reduce(LentProxyObject *self, PyObject *protocol)
{
    PyObject *copy = dict_copy(self, NULL);
    return copy ? Py_BuildValue("O(N)", &PyDict_Type, copy) : NULL;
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
    .sq_contains = (objobjproc) contains,
};

static PyMappingMethods dict_mapping = {
    .mp_length = (lenfunc) dict_length,
    .mp_subscript = (binaryfunc) dict_subscript,
    .mp_ass_subscript = (objobjargproc) dict_ass_subscript,
};

#define FAST(f) (PyCFunction)(void (*)(void)) f, METH_FASTCALL
static PyMethodDef dict_methods[] = {
    {"get", FAST(dict_get), NULL},
    {"setdefault", FAST(dict_setdefault), NULL},
    {"pop", FAST(dict_pop), NULL},
    {"popitem", (PyCFunction) dict_popitem, METH_NOARGS, NULL},
    {"clear", (PyCFunction) dict_clear_all, METH_NOARGS, NULL},
    {"update", (PyCFunction)(void (*)(void)) dict_update, METH_VARARGS | METH_KEYWORDS, NULL},
    {"copy", (PyCFunction) dict_copy, METH_NOARGS, NULL},
    {"fromkeys", dict_fromkeys, METH_VARARGS, NULL},
    {"keys", dict_keys, METH_NOARGS, NULL},
    {"values", dict_values, METH_NOARGS, NULL},
    {"items", dict_items, METH_NOARGS, NULL},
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
