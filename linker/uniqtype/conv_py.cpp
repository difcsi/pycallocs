#include "conv_py.hpp"
#include <pycpputils.hpp>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>

namespace linkpy::uq::py {

void *TypeInfo::*state = &TypeInfo::lang;

namespace {

const char *kind_name(Kind k)
{
    switch (k)
    {
    case Kind::Void: return "void";
    case Kind::Bool: return "_Bool";
    case Kind::SInt: case Kind::UInt: return "integer";
    case Kind::Float: return "floating-point";
    case Kind::CharPtr: return "char *";
    case Kind::Pointer: return "pointer";
    case Kind::Struct: return "struct";
    case Kind::CharArray: return "char array";
    case Kind::Unsupported: break;
    }
    return "unsupported";
}

// Kinds resolve refuses (void but as a return, unsupported ones).
bool refused(const TypeInfo &t, const char *way)
{
    PyErr_Format(PyExc_SystemError, "linkpy: a %s value cannot cross %s",
                 kind_name(t.kind), way);
    return false;
}

template <typename T>
T load(const void *src)
{
    T v;
    std::memcpy(&v, src, sizeof v);
    return v;
}

template <typename T>
void store(void *dst, T v)
{
    std::memcpy(dst, &v, sizeof v);
}

// As PyObject_to_T: an int, or a float truncated; the low t.size bytes, as
// the JIT path. Past the C type's 64-bit range it is an error, not a wrap,
// as in conv_lua.
bool int_from_py(PyObject *o, const TypeInfo &t, void *dst)
{
    const bool is_signed = t.kind == Kind::SInt;
    std::uint64_t v;
    if (PyLong_Check(o))
    {
        v = is_signed ? static_cast<std::uint64_t>(PyLong_AsLongLong(o)) : PyLong_AsUnsignedLongLong(o);
        if (v == static_cast<std::uint64_t>(-1) && PyErr_Occurred())
            return false;
    }
    else if (PyFloat_Check(o))
    {
        double d = PyFloat_AsDouble(o);
        // 2^63 and 2^64 are exact doubles; NaN fails both.
        if (is_signed ? !(d >= -0x1p63 && d < 0x1p63) : !(d > -1.0 && d < 0x1p64))
        {
            PyErr_Format(PyExc_OverflowError, "linkpy: %R does not fit a%s C integer", o,
                         is_signed ? "" : "n unsigned");
            return false;
        }
        v = is_signed ? static_cast<std::uint64_t>(static_cast<std::int64_t>(d)) : static_cast<std::uint64_t>(d);
    }
    else
    {
        PyErr_Format(PyExc_TypeError, "linkpy: expected an int or a float for a C integer, got %s",
                     Py_TYPE(o)->tp_name);
        return false;
    }
    switch (t.size)
    {
    case 1: store(dst, static_cast<std::uint8_t>(v)); return true;
    case 2: store(dst, static_cast<std::uint16_t>(v)); return true;
    case 4: store(dst, static_cast<std::uint32_t>(v)); return true;
    case 8: store(dst, v); return true;
    }
    PyErr_Format(PyExc_SystemError, "linkpy: a %u-byte C integer", t.size);
    return false;
}

// A Struct's member names, interned once and kept in t's state field for
// the interpreter's life, as field_name<M>() keeps the JIT path's. Interning
// can run the GC, and a __del__ can release the GIL to a thread that fills
// the field first: its names are kept, these dropped.
PyObject *const *names_of(const TypeInfo &t)
{
    // The field is mutable, but a member pointer cannot say so.
    void *&slot = const_cast<TypeInfo &>(t).*state;
    if (slot)
        return static_cast<PyObject *const *>(slot);
    const std::size_t n = t.members.size();
    auto *names = new (std::nothrow) PyObject *[n ? n : 1];
    if (!names)
    {
        PyErr_NoMemory();
        return nullptr;
    }
    for (std::size_t i = 0; i < n; ++i)
        if (!(names[i] = PyUnicode_InternFromString(t.members[i].name)))
        {
            while (i--)
                Py_DECREF(names[i]);
            delete[] names;
            return nullptr;
        }
    if (slot)
    {
        for (std::size_t i = 0; i < n; ++i)
            Py_DECREF(names[i]);
        delete[] names;
        return static_cast<PyObject *const *>(slot);
    }
    slot = names;
    return names;
}

// Looked up once: importing types per crossing cost more than the namespace.
// The import can release the GIL to a thread that looks it up first: the
// one it found is kept.
PyObject *namespace_type()
{
    static PyObject *cls;
    if (!cls)
    {
        PyObject *types = PyImport_ImportModule("types");
        if (!types)
            return nullptr;
        PyObject *found = PyObject_GetAttrString(types, "SimpleNamespace");
        Py_DECREF(types);
        if (cls)
            Py_XDECREF(found);
        else
            cls = found;
    }
    return cls;
}

// As T_to_PyObject: a SimpleNamespace, one attribute per member.
PyObject *struct_to_py(const TypeInfo &t, const char *src)
{
    PyObject *const *names = names_of(t);
    PyObject *cls = names ? namespace_type() : nullptr;
    PyObject *ns = cls ? PyObject_CallNoArgs(cls) : nullptr;
    if (!ns)
        return nullptr;
    for (std::size_t i = 0; i < t.members.size(); ++i)
    {
        const Member &m = t.members[i];
        PyObject *v = to_py(*m.type, src + m.offset);
        if (!v || PyObject_SetAttr(ns, names[i], v) < 0)
        {
            Py_XDECREF(v);
            Py_DECREF(ns);
            return nullptr;
        }
        Py_DECREF(v);
    }
    return ns;
}

// As PyObject_into_array: a bytes or bytearray of at most N bytes, the
// tail zeroed, so a char[N] reaches C NUL-terminated. field is the member's
// name, for the message.
bool array_from_py(PyObject *o, const TypeInfo &t, char *dst, const char *field)
{
    const char *buf;
    Py_ssize_t n;
    if (PyBytes_Check(o))
    {
        buf = PyBytes_AS_STRING(o);
        n = PyBytes_GET_SIZE(o);
    }
    else if (PyByteArray_Check(o))
    {
        buf = PyByteArray_AS_STRING(o);
        n = PyByteArray_GET_SIZE(o);
    }
    else
    {
        PyErr_Format(PyExc_TypeError, "field '%s' must be bytes or bytearray", field);
        return false;
    }
    if (n > static_cast<Py_ssize_t>(t.length))
    {
        PyErr_Format(PyExc_ValueError, "field '%s': %zd bytes do not fit a char[%u]", field, n, t.length);
        return false;
    }
    std::memcpy(dst, buf, static_cast<std::size_t>(n));
    std::memset(dst + n, 0, t.length - static_cast<std::size_t>(n));
    return true;
}

// As PyObject_to_T: getattr per member. Only a struct with padding of its
// own is cleared first; the members cover the rest.
bool struct_from_py(PyObject *o, const TypeInfo &t, char *dst)
{
    PyObject *const *names = names_of(t);
    if (!names)
        return false;
    if (t.has_padding)
        std::memset(dst, 0, t.size);
    for (std::size_t i = 0; i < t.members.size(); ++i)
    {
        const Member &m = t.members[i];
        PyObject *a = PyObject_GetAttr(o, names[i]);
        // Another error (a property's) is kept: it says more.
        if (!a)
        {
            if (PyErr_ExceptionMatches(PyExc_AttributeError))
                PyErr_Format(PyExc_AttributeError, "Missing attribute '%s'", m.name);
            return false;
        }
        bool ok;
        if (m.type->kind == Kind::CharArray)
            ok = array_from_py(a, *m.type, dst + m.offset, m.name);
        // Its UTF-8 is a's, which a result's member outlives. The JIT path
        // cannot convert one either.
        else if (m.type->kind == Kind::CharPtr)
        {
            PyErr_Format(PyExc_TypeError, "field '%s': a char * member cannot cross from Python", m.name);
            ok = false;
        }
        else if (!(ok = from_py(a, *m.type, dst + m.offset)))
        {
            char prefix[256];
            std::snprintf(prefix, sizeof prefix, "field '%s': ", m.name);
            prefix_error(prefix);
        }
        Py_DECREF(a);
        if (!ok)
            return false;
    }
    return true;
}

} // namespace

PyObject *to_py(const TypeInfo &t, const void *src)
{
    switch (t.kind)
    {
    case Kind::Bool: return PyBool_FromLong(load<std::uint8_t>(src));
    case Kind::SInt:
        switch (t.size)
        {
        case 1: return PyLong_FromLong(load<std::int8_t>(src));
        case 2: return PyLong_FromLong(load<std::int16_t>(src));
        case 4: return PyLong_FromLong(load<std::int32_t>(src));
        case 8: return PyLong_FromLongLong(load<std::int64_t>(src));
        }
        break;
    case Kind::UInt:
        switch (t.size)
        {
        case 1: return PyLong_FromUnsignedLong(load<std::uint8_t>(src));
        case 2: return PyLong_FromUnsignedLong(load<std::uint16_t>(src));
        case 4: return PyLong_FromUnsignedLong(load<std::uint32_t>(src));
        case 8: return PyLong_FromUnsignedLongLong(load<std::uint64_t>(src));
        }
        break;
    case Kind::Float:
        if (t.size == 4)
            return PyFloat_FromDouble(load<float>(src));
        if (t.size == 8)
            return PyFloat_FromDouble(load<double>(src));
        break;
    // As a top-level char * argument in the JIT path: a str, NULL as None.
    case Kind::CharPtr:
    {
        const char *s = load<const char *>(src);
        if (!s)
            Py_RETURN_NONE;
        return PyUnicode_FromString(linkpy::py::c_address(s));
    }
    // As arg_to_PyObject: a pycallocs proxy over the pointee, so Python's
    // writes reach C; NULL as None.
    case Kind::Pointer:
    {
        const void *p = load<const void *>(src);
        if (!p)
            Py_RETURN_NONE;
        return linkpy::py::proxy_from_c_ptr(p);
    }
    case Kind::Struct: return struct_to_py(t, static_cast<const char *>(src));
    // Whole, as T_to_PyObject: a length member, if any, says how much counts.
    case Kind::CharArray: return PyBytes_FromStringAndSize(static_cast<const char *>(src), t.length);
    default:
        refused(t, "into Python");
        return nullptr;
    }
    PyErr_Format(PyExc_SystemError, "linkpy: a %u-byte C %s", t.size, kind_name(t.kind));
    return nullptr;
}

void prefix_error(const char *prefix)
{
    PyObject *exc = PyErr_GetRaisedException();
    if (!exc)
        return;
    PyObject *str = PyObject_Str(exc);
    const char *s = str ? PyUnicode_AsUTF8(str) : nullptr;
    if (s && std::strncmp(s, "linkpy: ", 8) == 0)
        s += 8;
    PyObject *msg = s ? PyUnicode_FromFormat("linkpy: %s%s", prefix, s) : nullptr;
    PyObject *outer = msg ? PyObject_CallOneArg(reinterpret_cast<PyObject *>(Py_TYPE(exc)), msg) : nullptr;
    Py_XDECREF(msg);
    Py_XDECREF(str);
    if (outer && PyExceptionInstance_Check(outer))
    {
        Py_DECREF(exc);
        PyErr_SetRaisedException(outer);
        return;
    }
    Py_XDECREF(outer);
    PyErr_Clear();
    PyErr_SetRaisedException(exc);
}

bool from_py(PyObject *o, const TypeInfo &t, void *dst)
{
    switch (t.kind)
    {
    case Kind::Bool:
    {
        int b = PyObject_IsTrue(o);
        if (b < 0)
            return false;
        store(dst, static_cast<std::uint8_t>(b));
        return true;
    }
    case Kind::SInt:
    case Kind::UInt: return int_from_py(o, t, dst);
    // As PyObject_to_T<float/double>: an int through C long, or a float.
    case Kind::Float:
    {
        double d;
        if (PyLong_Check(o))
        {
            long l = PyLong_AsLong(o);
            if (l == -1 && PyErr_Occurred())
                return false;
            d = static_cast<double>(l);
        }
        else if (PyFloat_Check(o))
            d = PyFloat_AsDouble(o);
        else
        {
            PyErr_Format(PyExc_TypeError, "linkpy: expected an int or a float for a C %s, got %s",
                         t.size == 4 ? "float" : "double", Py_TYPE(o)->tp_name);
            return false;
        }
        if (t.size == 4)
            store(dst, static_cast<float>(d));
        else
            store(dst, d);
        return true;
    }
    case Kind::CharPtr:
    {
        const char *s = nullptr;
        if (o != Py_None)
        {
            if (!PyUnicode_Check(o))
            {
                PyErr_Format(PyExc_TypeError, "linkpy: expected a str or None for a C char *, got %s",
                             Py_TYPE(o)->tp_name);
                return false;
            }
            s = PyUnicode_AsUTF8(o);
            if (!s)
                return false;
        }
        store(dst, s);
        return true;
    }
    // As the host bindings: the proxy's address. ptr_from_proxy throws, and
    // nothing may unwind out of here.
    case Kind::Pointer:
        try
        {
            store(dst, linkpy::py::ptr_from_proxy(o));
            return true;
        }
        catch (const std::runtime_error &e)
        {
            PyErr_SetString(PyExc_TypeError, e.what());
            return false;
        }
        catch (const std::bad_alloc &)
        {
            PyErr_NoMemory();
            return false;
        }
    case Kind::Struct: return struct_from_py(o, t, static_cast<char *>(dst));
    // Only a struct member: C passes and returns no arrays.
    case Kind::CharArray: return array_from_py(o, t, static_cast<char *>(dst), "?");
    default: return refused(t, "from Python");
    }
}

} // namespace linkpy::uq::py
