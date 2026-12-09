#include "conv_py.hpp"
#include <cstdint>
#include <cstring>

namespace linkpy::uq::py {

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

// Kinds a later converter takes on; resolve admits them already.
bool not_yet(const TypeInfo &t, const char *way)
{
    PyErr_Format(PyExc_NotImplementedError, "linkpy: a %s value cannot cross %s yet",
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

// As PyObject_to_T: an int, or a float truncated; the low t.size bytes.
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
        return PyUnicode_FromString(s);
    }
    default:
        not_yet(t, "into Python");
        return nullptr;
    }
    PyErr_Format(PyExc_SystemError, "linkpy: a %u-byte C %s", t.size, kind_name(t.kind));
    return nullptr;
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
    default: return not_yet(t, "from Python");
    }
}

} // namespace linkpy::uq::py
