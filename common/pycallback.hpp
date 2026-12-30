#pragma once
// C functions passed to Python: a struct of a function and the void *self it
// takes first becomes a callable. Included by a linkstub only if one of its
// functions takes such a struct. The linker has checked the types
// (check_signature in dwarfmap.cpp).
#include <algorithm>
#include <array>
#include <tuple>
#include <vector>
#include "pycpputils.hpp"
#include "pyproxy.hpp"

namespace linkpy::py {

// What the arguments of one call borrow, until C has returned.
class Arguments
{
    std::vector<PyObject *, PyAllocator<PyObject *>> objects;
    std::vector<Py_buffer, PyAllocator<Py_buffer>> buffers;
    std::vector<void *, PyAllocator<void *>> arrays;
    void *lent = nullptr;   // the objects C has for the call, in `handles`

public:
    Arguments() = default;
    Arguments(const Arguments &) = delete;
    Arguments &operator=(const Arguments &) = delete;
    ~Arguments()
    {
        if (lent != nullptr)
            handles->end(lent);
        for (Py_buffer &b : buffers)
            PyBuffer_Release(&b);
        for (void *a : arrays)
            PyMem_Free(a);
        for (PyObject *o : objects)
            Py_DECREF(o);
    }
    PyObject *own(PyObject *object)
    {
        if (object != nullptr)
            objects.push_back(object);
        return object;
    }
    // The memory of a bytearray, which cannot be resized meanwhile.
    bool open(PyObject *object, Bytes &out)
    {
        Py_buffer buffer;
        if (PyObject_GetBuffer(object, &buffer, PyBUF_SIMPLE) < 0)
            return false;
        buffers.push_back(buffer);
        out = {static_cast<const char *>(buffer.buf), static_cast<std::size_t>(buffer.len)};
        return true;
    }
    void lend(PyObject *object)
    {
        if (handles != nullptr)
            handles->lend(lent, object);
    }
    void *zeroed(std::size_t count, std::size_t size)
    {
        void *array = PyMem_Calloc(count, size);
        if (array == nullptr)
            PyErr_NoMemory();
        else
            arrays.push_back(array);
        return array;
    }
};

// Where in a call's arguments a value is, for messages.
struct Place
{
    const Place *outer;
    const char *what;        // a format with one %s or %zd
    const char *name;
    Py_ssize_t index;

    std::string text() const
    {
        char part[256];
        if (name != nullptr)
            std::snprintf(part, sizeof part, what, name);
        else
            std::snprintf(part, sizeof part, what, index);
        return outer == nullptr ? part : outer->text() + part;
    }
};

inline bool wrong_type(const Place &at, const char *expected, PyObject *value)
{
    PyErr_Format(PyExc_TypeError, "%s: expected %s, not %s", at.text().c_str(), expected, Py_TYPE(value)->tp_name);
    return false;
}

// Say where in the arguments the current exception, one of Python's own, comes from.
inline bool failed_at(const Place &at)
{
#if PY_VERSION_HEX >= 0x030C0000
    PyObject *exc = PyErr_GetRaisedException();
    PyRef done(PyObject_CallMethod(exc, "add_note", "s", ("in " + at.text()).c_str()));
    PyErr_Clear();
    PyErr_SetRaisedException(exc);
#else
    (void) at;
#endif
    return false;
}

// A struct of a pointer to const bytes or characters and their number.
template <typename T>
consteval bool is_buffer()
{
    constexpr auto m = members_of<T>();
    if constexpr (m.size() == 2)
    {
        using Data = [:std::meta::type_of(m[0]):];
        using Length = [:std::meta::type_of(m[1]):];
        using Element = std::remove_pointer_t<Data>;
        if constexpr (std::is_pointer_v<Data> && (std::is_integral_v<Element> || std::is_enum_v<Element>))
            return std::is_const_v<Element> && sizeof(Element) == 1 && is_length<Length>;
        else
            return false;
    }
    else
        return false;
}

// A struct of a pointer to structs and their number.
template <typename T>
consteval bool is_array()
{
    constexpr auto m = members_of<T>();
    if constexpr (m.size() == 2)
    {
        using Data = [:std::meta::type_of(m[0]):];
        using Length = [:std::meta::type_of(m[1]):];
        return std::is_pointer_v<Data> && !std::is_same_v<Data, ::linkpy_object *>
            && std::is_class_v<std::remove_pointer_t<Data>> && is_length<Length>;
    }
    else
        return false;
}

// A member of a struct from Python that points to a const struct: NULL if it is not there.
template <typename T>
constexpr bool is_optional_struct = std::is_pointer_v<T> && std::is_const_v<std::remove_pointer_t<T>>
    && std::is_class_v<std::remove_pointer_t<T>>;

// A pointer to a const number: NULL if Python leaves the argument out.
template <typename T>
constexpr bool is_optional_number = std::is_pointer_v<T> && !std::is_same_v<T, const char *>
    && std::is_const_v<std::remove_pointer_t<T>> && std::is_arithmetic_v<std::remove_pointer_t<T>>;

template <typename T>
bool from_python(PyObject *value, T &out, Arguments &held, const Place &at);

template <typename Length>
bool set_length(Py_ssize_t n, Length &out, const Place &at)
{
    if (static_cast<unsigned long long>(n) > max_length<Length>())
    {
        PyErr_Format(PyExc_OverflowError, "the length %zd does not fit a C integer of %zu bytes", n, sizeof(Length));
        return failed_at(at);
    }
    out = static_cast<Length>(n);
    return true;
}

template <typename T>
bool buffer_from_python(PyObject *value, T &out, Arguments &held, const Place &at)
{
    constexpr auto data = members_of<T>()[0];
    constexpr auto len = members_of<T>()[1];
    using Data = [:std::meta::type_of(data):];
    Bytes bytes;
    PyRef encoded;
    if (PyByteArray_Check(value) && as<Data> != As::Utf8)
    {
        if (!held.open(value, bytes))
            return failed_at(at);
    }
    else if (!has_bytes(value, as<Data>, bytes, encoded))
        return wrong_type(at, as<Data> == As::Latin1 ? "str or bytes" : as<Data> == As::Utf8 ? "str" : "bytes", value);
    if (PyErr_Occurred())
        return failed_at(at);
    if (encoded.p != nullptr)
        held.own(Py_NewRef(encoded.p));
    out.[:data:] = reinterpret_cast<Data>(bytes.data);
    return set_length(static_cast<Py_ssize_t>(bytes.len), out.[:len:], at);
}

template <typename T>
bool array_from_python(PyObject *value, T &out, Arguments &held, const Place &at)
{
    constexpr auto data = members_of<T>()[0];
    constexpr auto len = members_of<T>()[1];
    using Data = [:std::meta::type_of(data):];
    using Item = std::remove_const_t<std::remove_pointer_t<Data>>;
    if (PyUnicode_Check(value) || PyBytes_Check(value) || PyByteArray_Check(value) || is_dict_like(value) || is_data_proxy(value)
        || !is_iterable(value))
        return wrong_type(at, "a list or tuple", value);
    // What it has may change before C returns.
    PyObject *values = PyTuple_Check(value) ? value : held.own(PySequence_Tuple(value));
    if (values == nullptr)
        return PyList_Check(value) ? false : failed_at(at);
    const Py_ssize_t n = PyTuple_GET_SIZE(values);
    auto *items = static_cast<Item *>(held.zeroed(static_cast<std::size_t>(n), sizeof(Item)));
    if (items == nullptr)
        return false;
    for (Py_ssize_t i = 0; i < n; ++i)
        if (!from_python(PyTuple_GET_ITEM(values, i), items[i], held, Place{&at, ", item %zd", nullptr, i}))
            return false;
    out.[:data:] = items;
    return set_length(n, out.[:len:], at);
}

// What the key `name` of a dict has, which `held` holds; nullptr if nothing, and with an exception if that failed.
inline PyObject *value_of_key(PyObject *dict, PyObject *name, Arguments &held)
{
    if (PyDict_Check(dict))
        return held.own(Py_XNewRef(PyDict_GetItemWithError(dict, name)));
    PyObject *value = PyObject_GetItem(dict, name);
    if (value == nullptr && PyErr_ExceptionMatches(PyExc_KeyError))
        PyErr_Clear();
    return held.own(value);
}

template <typename T>
bool struct_from_dict(PyObject *dict, T &out, Arguments &held, const Place &at)
{
    template for (constexpr auto member : members_of<T>())
    {
        if constexpr (is_len(member))
            continue;
        else
        {
            using M = std::remove_cvref_t<decltype(out.[:member:])>;
            constexpr auto len = len_of<T>(member);
            constexpr const char *name = std::define_static_string(std::meta::identifier_of(member));
            const Place place{&at, ", key '%s'", name, 0};
            PyObject *value = value_of_key(dict, field_name<member>(), held);
            if (value == nullptr && PyErr_Occurred())
                return failed_at(place);
            if constexpr (std::is_same_v<M, ::linkpy_object *>
                          || (len == std::meta::info{} && std::is_pointer_v<M> && std::is_const_v<std::remove_pointer_t<M>>))
                if (value == nullptr || value == Py_None)
                    continue;
            if (value == nullptr)
            {
                PyErr_Format(PyExc_TypeError, "%s: the key '%s' is missing", at.text().c_str(), name);
                return false;
            }
            if constexpr (len != std::meta::info{})
            {
                Counted<M> both{};
                if (!from_python(value, both, held, place))
                    return false;
                out.[:member:] = both.data;
                out.[:len:] = static_cast<data_len>(both.len);
            }
            else if (!from_python(value, out.[:member:], held, place))
                return false;
        }
    }
    return true;
}

template <typename T>
bool struct_from_python(PyObject *value, T &out, Arguments &held, const Place &at)
{
    if constexpr (is_tuple<T>())
    {
        if (PyList_Check(value) && (value = held.own(PyList_AsTuple(value))) == nullptr)
            return false;
    }
    else if (is_dict_like(value))
        return struct_from_dict(value, out, held, at);

    constexpr Py_ssize_t count = static_cast<Py_ssize_t>(std::ranges::count_if(members_of<T>(), [](std::meta::info m) { return !is_len(m); }));
    const auto expected = [&](const char *attribute) {
        const std::string what = "a tuple of " + std::to_string(count) + " items or an object with attribute '" + attribute + "'";
        if (!PyTuple_Check(value))
            return wrong_type(at, what.c_str(), value);
        PyErr_Format(PyExc_TypeError, "%s: expected %s, not a tuple of %zd", at.text().c_str(), what.c_str(),
                     PyTuple_GET_SIZE(value));
        return false;
    };
    const bool tuple = PyTuple_Check(value);
    Py_ssize_t i = 0;
    template for (constexpr auto member : members_of<T>())
    {
        if constexpr (is_len(member))
            continue;
        else
        {
            constexpr auto len = len_of<T>(member);
            constexpr const char *name = std::define_static_string(std::meta::identifier_of(member));
            PyObject *item;
            if (tuple)
            {
                if (PyTuple_GET_SIZE(value) != count)
                    return expected(name);
                item = PyTuple_GET_ITEM(value, i++);
            }
            else
            {
                item = held.own(PyObject_GetAttr(value, field_name<member>()));
                if (item == nullptr)
                {
                    if (!PyErr_ExceptionMatches(PyExc_AttributeError))
                        return failed_at(Place{&at, ", member '%s'", name, 0});
                    PyErr_Clear();
                    return expected(name);
                }
            }
            const Place place{&at, ", member '%s'", name, 0};
            if constexpr (len != std::meta::info{})
            {
                Counted<std::remove_cvref_t<decltype(out.[:member:])>> both{};
                if (!from_python(item, both, held, place))
                    return false;
                out.[:member:] = both.data;
                out.[:len:] = static_cast<data_len>(both.len);
            }
            else if (!from_python(item, out.[:member:], held, place))
                return false;
        }
    }
    return true;
}

// `value` as the C argument `out`, which is zero; false with an exception set.
template <typename T>
bool from_python(PyObject *value, T &out, Arguments &held, const Place &at)
{
    if constexpr (std::is_same_v<T, ::linkpy_object *>)
    {
        if (value == Py_None)
            return true;
        out = reinterpret_cast<::linkpy_object *>(value);
        held.lend(value);
        return true;
    }
    else if constexpr (std::is_same_v<T, bool>)
    {
        if (!PyBool_Check(value))
            return wrong_type(at, "bool", value);
        out = value == Py_True;
        return true;
    }
    else if constexpr (std::is_enum_v<T>)
    {
        std::underlying_type_t<T> v{};
        const bool ok = from_python(value, v, held, at);
        out = static_cast<T>(v);
        return ok;
    }
    else if constexpr (std::is_integral_v<T>)
    {
        if (!PyLong_Check(value) || PyBool_Check(value))
            return wrong_type(at, "int", value);
        return fits_integer(value, out) || failed_at(at);
    }
    else if constexpr (std::is_floating_point_v<T>)
    {
        if (!PyFloat_Check(value) && (!PyLong_Check(value) || PyBool_Check(value)))
            return wrong_type(at, "float", value);
        const double v = PyFloat_AsDouble(value);
        if (v == -1.0 && PyErr_Occurred())
            return failed_at(at);
        out = static_cast<T>(v);
        if (std::isinf(out) && !std::isinf(v))
        {
            PyErr_Format(PyExc_OverflowError, "Python float %R does not fit a C float", value);
            return failed_at(at);
        }
        return true;
    }
    else if constexpr (is_optional_number<T>)
    {
        using Number = std::remove_const_t<std::remove_pointer_t<T>>;
        auto *number = static_cast<Number *>(held.zeroed(1, sizeof(Number)));
        out = number;
        return number != nullptr && from_python(value, *number, held, at);
    }
    else if constexpr (is_optional_struct<T>)
    {
        using Struct = std::remove_const_t<std::remove_pointer_t<T>>;
        auto *made = static_cast<Struct *>(held.zeroed(1, sizeof(Struct)));
        out = made;
        return made != nullptr && from_python(value, *made, held, at);
    }
    else if constexpr (std::is_same_v<T, const char *>)
    {
        if (value == Py_None)
            return true;
        if (is_text_proxy(value) && (value = held.own(PyObject_Str(value))) == nullptr)
            return failed_at(at);
        if (!PyUnicode_Check(value))
            return wrong_type(at, "str or None", value);
        Py_ssize_t n;
        out = PyUnicode_AsUTF8AndSize(value, &n);
        if (out == nullptr)
            return failed_at(at);
        if (std::strlen(out) != static_cast<std::size_t>(n))
        {
            PyErr_SetString(PyExc_ValueError, "embedded null character");
            return failed_at(at);
        }
        return true;
    }
    else if constexpr (is_buffer<T>())
        return buffer_from_python(value, out, held, at);
    else
    {
        // A list can be in itself.
        if (Py_EnterRecursiveCall(" while converting an argument for C"))
            return false;
        bool ok;
        if constexpr (is_array<T>())
            ok = array_from_python(value, out, held, at);
        else
            ok = struct_from_python(value, out, held, at);
        Py_LeaveRecursiveCall();
        return ok;
    }
}

// Lets Alaska know of a Python thread that calls C: it has not seen it start.
extern "C" void alaska_join_thread() __attribute__((weak));
inline void join_alaska()
{
    static thread_local bool joined = false;
    if (alaska_join_thread != nullptr && !std::exchange(joined, true))
        alaska_join_thread();
}

// One call of a C function from Python, while linkpy_raise can be used. If its result may
// be an object, it holds what C releases meanwhile until that is converted.
class RaiseScope
{
    RaiseScope *outer;
    char *message = nullptr;
    const bool returns_object;
    std::vector<PyObject *> released;

public:
    explicit RaiseScope(bool returns_object) noexcept;
    ~RaiseScope();
    RaiseScope(const RaiseScope &) = delete;
    RaiseScope &operator=(const RaiseScope &) = delete;
    static bool set(const char *message) noexcept;
    static void keep(PyObject *object);
    // Raise what C asked for, if it did.
    bool raised() const noexcept;
};

template <typename R>
constexpr bool may_have_object = std::is_same_v<R, ::linkpy_object *> || std::is_class_v<R>;

template <typename R>
bool is_error(const R &result)
{
    if constexpr (is_tagged<R>())
        return static_cast<unsigned long long>(result.[:members_of<R>()[0]:]) == 0;
    else
        return false;
}

// The Python value of the result of the C function `name`, or nullptr with an exception set.
template <typename R>
PyObject *result_to_python(const R &result, const char *name)
{
    if (is_error(result))
        return PyErr_Format(PyExc_RuntimeError, "%s() failed", name);
    if constexpr (std::is_same_v<R, const char *>)
    {
        if (result == nullptr)
            Py_RETURN_NONE;
        return PyUnicode_FromString(InPlace(result).get());
    }
    else
        try
        {
            const Taking taking;
            return T_to_PyObject(result);
        }
        catch (const std::exception &e)
        {
            return PyErr_Format(PyExc_RuntimeError, "the result of %s(): %s", name, e.what());
        }
}

template <typename F>
struct FunctionType;

template <typename R, typename... Args>
struct FunctionType<R (*)(void *, Args...)>
{
    using Result = R;
    static constexpr std::size_t arguments = sizeof...(Args);
};

template <typename F>
struct BoundCall;

template <typename R, typename... Args>
struct BoundCall<R (*)(void *, Args...)>
{
    // A linkpy_len is no argument of its own in Python.
    static constexpr std::size_t count = sizeof...(Args);
    static constexpr std::array<bool, count + 1> lens{std::is_same_v<Args, data_len>..., false};
    static constexpr Py_ssize_t argument(std::size_t i) { return static_cast<Py_ssize_t>(i) - std::count(lens.begin(), lens.begin() + i, true); }

    static constexpr Py_ssize_t most = argument(count);
    // All but the linkpy_object arguments and optional numbers at the end.
    static constexpr Py_ssize_t least = [] {
        std::size_t i = 0;
        Py_ssize_t last = 0;
        ((last = !lens[i + 1] && (std::is_same_v<Args, ::linkpy_object *> || is_optional_number<Args> || std::is_same_v<Args, data_len>)
              ? last : argument(i) + 1, ++i), ...);
        return last;
    }();

    template <std::size_t I>
    static bool convert(std::tuple<Args...> &values, PyObject *const *args, Py_ssize_t given, Arguments &held, const Place &function)
    {
        const Place place{&function, "argument %zd", nullptr, argument(I) + 1};
        if (lens[I] || argument(I) >= given)
            return true;
        PyObject *value = args[argument(I)];
        if constexpr (lens[I + 1])
        {
            Counted<std::tuple_element_t<I, std::tuple<Args...>>> both{};
            if (!from_python(value, both, held, place))
                return false;
            std::get<I>(values) = both.data;
            std::get<I + 1>(values) = static_cast<data_len>(both.len);
            return true;
        }
        else if constexpr (!lens[I])
            return from_python(value, std::get<I>(values), held, place);
        else
            return true;
    }

    static bool count_fits(const char *name, Py_ssize_t given)
    {
        if (given >= least && given <= most)
            return true;
        if (least == most)
            PyErr_Format(PyExc_TypeError, "%s() takes %zd argument%s (%zd given)", name, most, most == 1 ? "" : "s", given);
        else
            PyErr_Format(PyExc_TypeError, "%s() takes from %zd to %zd arguments (%zd given)", name, least, most, given);
        return false;
    }

    template <std::size_t... I>
    static PyObject *call(R (*fn)(void *, Args...), void *self, const char *name, PyObject *const *args,
                          Py_ssize_t given, std::index_sequence<I...>)
    {
        if (!count_fits(name, given))
            return nullptr;
        join_alaska();
        Arguments held;
        std::tuple<Args...> values{};
        const Place function{nullptr, "%s() ", name, 0};
        if (!(convert<I>(values, args, given, held, function) && ...))
            return nullptr;
        RaiseScope scope(may_have_object<R>);
        if constexpr (std::is_void_v<R>)
        {
            fn(self, std::get<I>(values)...);
            if (scope.raised())
                return nullptr;
            Py_RETURN_NONE;
        }
        else
        {
            const R result = fn(self, std::get<I>(values)...);
            if (scope.raised())
                return nullptr;
            PyObject *value = result_to_python(result, name);
            free_given(result);
            return value;
        }
    }

    // The next item from a function without arguments; nullptr without an
    // exception when it has no value.
    static PyObject *next(R (*fn)(void *, Args...), void *self, const char *name)
    {
        join_alaska();
        RaiseScope scope(may_have_object<R>);
        const R result = fn(self);
        if (scope.raised() || is_no_value(result))
            return nullptr;
        PyObject *item = result_to_python(result, name);
        free_given(result);
        return item;
    }

    static PyObject *call(R (*fn)(void *, Args...), void *self, const char *name, PyObject *const *args, Py_ssize_t given)
    {
        return call(fn, self, name, args, given, std::index_sequence_for<Args...>());
    }
};

template <typename T>
struct Callable
{
    static constexpr const char *name = struct_name<T>();

    static PyObject *call(PyObject *self, PyObject *const *args, Py_ssize_t given) noexcept
    {
        const T &bound = *static_cast<T *>(PyCapsule_GetPointer(self, nullptr));
        using F = [:std::meta::type_of(members_of<T>()[0]):];
        return BoundCall<F>::call(bound.[:members_of<T>()[0]:], bound.[:members_of<T>()[1]:], name, args, given);
    }

    static void destroy(PyObject *capsule)
    {
        py_delete(static_cast<T *>(PyCapsule_GetPointer(capsule, nullptr)));
        Py_XDECREF(static_cast<PyObject *>(PyCapsule_GetContext(capsule)));
    }

    static inline PyMethodDef method{name, reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(call)),
                                     METH_FASTCALL, nullptr};
};

// `bound` as a Python callable, a new reference: None without a function, or
// nullptr with an exception set.
template <typename T>
PyObject *callable(const T &bound)
{
    if (bound.[:members_of<T>()[0]:] == nullptr)
        Py_RETURN_NONE;
    PyRef held(hold_self(bound));
    T *copy = py_new<T>(bound);
    PyRef capsule(PyCapsule_New(copy, nullptr, Callable<T>::destroy));
    if (capsule.get() == nullptr)
    {
        py_delete(copy);
        return nullptr;
    }
    PyCapsule_SetContext(capsule.get(), Py_XNewRef(held.get()));
    return PyCFunction_New(&Callable<T>::method, capsule.get());
}

} // namespace linkpy::py
