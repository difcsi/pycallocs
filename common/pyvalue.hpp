#pragma once
// Values from C that are more than a number, a string or a struct: text, bytes,
// lists, dicts and tagged structs. The linker has checked their types (ToPython
// in dwarfmap.cpp).
#include <Python.h>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include "pytagged.hpp"

namespace linkpy::py {

template <typename T>
PyObject *T_to_PyObject(const T &value);

// A pointer among members or parameters and the linkpy_len after it, as the struct they
// would be.
template <typename Data>
struct Counted
{
    Data data;
    std::size_t len;
};

// The linkpy_len after `member` in T, or a null reflection.
template <typename T>
consteval std::meta::info len_of(std::meta::info member)
{
    const auto members = std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current());
    for (std::size_t i = 0; i + 1 < members.size(); ++i)
        if (members[i] == member && std::meta::type_of(members[i + 1]) == ^^data_len)
            return members[i + 1];
    return {};
}

consteval bool is_len(std::meta::info member)
{
    return std::meta::type_of(member) == ^^data_len;
}

// The name of a struct, for Python.
template <typename T>
consteval const char *struct_name()
{
    return std::define_static_string(std::meta::has_identifier(^^T) ? std::string(std::meta::identifier_of(^^T)) : "unnamed");
}

// While the result of a C function is converted, which gives its memory away.
struct Taking
{
    static inline thread_local bool active = false;
    const bool outer = std::exchange(active, true);
    Taking() = default;
    ~Taking() { active = outer; }
    Taking(const Taking &) = delete;
    Taking &operator=(const Taking &) = delete;
};

// A block of bytes that C gives away, as a body that is Python's (pyproxy.hpp).
PyObject *adopt(unsigned char *block);

// The types of the two members of a struct of two, else void.
template <typename T, std::size_t I>
consteval std::meta::info member_type()
{
    if constexpr (std::is_class_v<T> && std::is_aggregate_v<T>)
        if (members_of<T>().size() == 2)
            return std::meta::type_of(members_of<T>()[I]);
    return ^^void;
}

template <typename T>
consteval bool is_text()
{
    using Data = [:member_type<T, 0>():];
    using Length = [:member_type<T, 1>():];
    return std::is_pointer_v<Data> && as<Data> != As::Bytes && is_length<Length>;
}

template <typename T>
consteval bool is_bytes()
{
    using Data = [:member_type<T, 0>():];
    using Length = [:member_type<T, 1>():];
    return std::is_pointer_v<Data> && std::is_same_v<std::remove_cv_t<std::remove_pointer_t<Data>>, unsigned char>
        && is_length<Length>;
}

template <typename T>
consteval bool points_to_items()
{
    using Data = [:member_type<T, 0>():];
    using Item = std::remove_cv_t<std::remove_pointer_t<Data>>;
    return std::is_pointer_v<Data> && !std::is_same_v<Item, ::linkpy_object>
        && (std::is_class_v<Item> || std::is_same_v<Data, unsigned char **>);
}

template <typename T>
consteval bool is_list()
{
    using Length = [:member_type<T, 1>():];
    return points_to_items<T>() && is_length<Length>;
}

template <typename T>
consteval bool is_dict()
{
    using Length = [:member_type<T, 1>():];
    return points_to_items<T>() && std::is_same_v<Length, dict_len>;
}

// A struct whose members are _0, _1, ... in order.
template <typename T>
consteval bool is_tuple()
{
    if constexpr (std::is_class_v<T> && std::is_aggregate_v<T>)
    {
        std::size_t i = 0;
        for (std::meta::info m : members_of<T>())
        {
            char name[24] = "_";
            char *end = std::to_chars(name + 1, name + sizeof name, i++).ptr;
            if (!std::meta::has_identifier(m) || std::meta::identifier_of(m) != std::string_view(name, end))
                return false;
        }
        return i > 0;
    }
    else
        return false;
}

consteval bool is_self(std::meta::info type)
{
    return type == ^^void * || type == std::meta::dealias(^^held_self);
}

// A struct of two or more functions and the self they take, which is last.
template <typename T>
consteval bool is_object()
{
    if constexpr (std::is_class_v<T> && std::is_aggregate_v<T>)
    {
        const auto m = std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current());
        if (m.size() < 3 || !is_self(std::meta::type_of(m.back())))
            return false;
        for (std::size_t i = 0; i + 1 < m.size(); ++i)
            if (!std::meta::is_pointer_type(std::meta::type_of(m[i]))
                || !std::meta::is_function_type(std::meta::remove_pointer(std::meta::type_of(m[i]))))
                return false;
        return true;
    }
    else
        return false;
}

// It as a Python object with those methods (pyobject.hpp).
template <typename T>
PyObject *object_to_python(const T &functions);

// A value of C's that cannot be a Python value, and where in an argument it is.
struct Unconvertible : std::runtime_error
{
    std::string place;
    std::string reason;
    Unconvertible(std::string at, std::string why)
        : std::runtime_error(at.empty() ? why : at + ": " + why), place(std::move(at)), reason(std::move(why)) {}
    explicit Unconvertible(std::string why) : Unconvertible("", std::move(why)) {}
    Unconvertible in(const std::string &outer) const { return {place.empty() ? outer : outer + ", " + place, reason}; }
};

// Throws the current Python exception as an Unconvertible.
[[noreturn]] void python_failed();

inline PyObject *checked(PyObject *object)
{
    if (object == nullptr)
        python_failed();
    return object;
}

// The first of `counted`'s items and how many there are.
template <typename T>
auto items_of(const T &counted, Py_ssize_t &n)
{
    constexpr auto data = members_of<T>()[0];
    constexpr auto len = members_of<T>()[1];
    n = static_cast<Py_ssize_t>(counted.[:len:]);
    if (n < 0)
        throw Unconvertible("a length of " + std::to_string(n));
    if (counted.[:data:] == nullptr && n > 0)
        throw Unconvertible("a NULL pointer with a length of " + std::to_string(n));
    return counted.[:data:];
}

template <typename T>
PyObject *text_to_python(const T &text)
{
    Py_ssize_t n;
    const auto *data = items_of(text, n);
    const InPlace in(data);
    const char *characters = n ? reinterpret_cast<const char *>(in.get()) : "";
    if constexpr (as<decltype(data)> == As::Utf8)
        return checked(PyUnicode_DecodeUTF8(characters, n, "replace"));
    else
        return checked(PyUnicode_DecodeLatin1(characters, n, "strict"));
}

template <typename T>
PyObject *bytes_to_python(const T &bytes)
{
    Py_ssize_t n;
    const auto *data = items_of(bytes, n);
    return checked(PyBytes_FromStringAndSize(n ? reinterpret_cast<const char *>(InPlace(data).get()) : "", n));
}

// T_to_PyObject for a value in another: `where` it is, for messages.
template <typename T>
PyObject *part_to_python(const T &value, const char *where)
{
    try
    {
        return T_to_PyObject(value);
    }
    catch (const Unconvertible &e)
    {
        throw e.in(std::string("member '") + where + "'");
    }
}

// An object C has, which may be a symbol from dlsym.
inline PyObject *object_from_c(::linkpy_object *address)
{
    if (address == nullptr)
        Py_RETURN_NONE;
    PyObject *symbol = handles == nullptr ? nullptr : handles->behind(address);
    return Py_NewRef(symbol != nullptr ? symbol : reinterpret_cast<PyObject *>(address));
}

template <typename T>
PyObject *tuple_to_python(const T &values)
{
    PyRef result(checked(PyTuple_New(members_of<T>().size())));
    Py_ssize_t i = 0;
    template for (constexpr auto member : members_of<T>())
        PyTuple_SET_ITEM(result.get(), i++,
                         part_to_python(values.[:member:], std::define_static_string(std::meta::identifier_of(member))));
    return Py_NewRef(result.get());
}

template <typename T>
PyObject *list_to_python(const T &list)
{
    Py_ssize_t n;
    const InPlace items(items_of(list, n));
    PyRef result(checked(PyList_New(n)));
    for (Py_ssize_t i = 0; i < n; ++i)
        try
        {
            PyList_SET_ITEM(result.get(), i, T_to_PyObject(items[i]));
        }
        catch (const Unconvertible &e)
        {
            throw e.in("item " + std::to_string(i));
        }
    return Py_NewRef(result.get());
}

template <typename T>
PyObject *dict_to_python(const T &dict)
{
    Py_ssize_t n;
    const InPlace items(items_of(dict, n));
    PyRef result(checked(PyDict_New()));
    for (Py_ssize_t i = 0; i < n; ++i)
        try
        {
            PyRef key(part_to_python(items[i].key, "key"));
            PyRef value(part_to_python(items[i].value, "value"));
            if (PyDict_SetItem(result.get(), key.get(), value.get()) < 0)
                python_failed();
        }
        catch (const Unconvertible &e)
        {
            throw e.in("item " + std::to_string(i));
        }
    return Py_NewRef(result.get());
}

// Whether a tagged struct declares the tag for no value, and has it.
template <typename T>
bool is_no_value(const T &tagged)
{
    constexpr auto tag = members_of<T>()[0];
    using Tag = [:std::meta::type_of(tag):];
    using Arms = [:std::meta::type_of(members_of<T>()[1]):];
    constexpr std::size_t none = members_of<Arms>().size() + 1;
    constexpr bool declared = std::meta::enumerators_of(^^Tag).size() == none + 1;
    return declared && static_cast<unsigned long long>(tagged.[:tag:]) == none;
}

template <typename T>
PyObject *tagged_to_python(const T &tagged)
{
    constexpr auto tag = members_of<T>()[0];
    constexpr auto arms = members_of<T>()[1];
    using Arms = [:std::meta::type_of(arms):];
    const auto which = static_cast<unsigned long long>(tagged.[:tag:]);
    if (which == 0)
        throw Unconvertible("its tag is the error");
    if (is_no_value(tagged))
        return Py_NewRef(Py_None);
    PyObject *result = nullptr;
    std::size_t index = 0;
    template for (constexpr auto arm : members_of<Arms>())
        if (++index == which)
            result = T_to_PyObject(tagged.[:arms:].[:arm:]);
    if (result == nullptr)
        throw Unconvertible("its tag is " + std::to_string(which) + ", which no arm has");
    return result;
}

// Free what a C function called from Python gave with its result: the data of
// text, bytes, lists and dicts that is not const, the items' before the array.
template <typename T>
void free_given(const T &value) noexcept;

template <typename T>
void free_data(const T &counted) noexcept
{
    constexpr auto data = members_of<T>()[0];
    using Data = [:std::meta::type_of(data):];
    if constexpr (!std::is_const_v<std::remove_pointer_t<Data>>)
        free_from_c(counted.[:data:]);
}

template <typename T>
void free_items(const T &counted) noexcept
{
    constexpr auto data = members_of<T>()[0];
    constexpr auto len = members_of<T>()[1];
    if (counted.[:data:] != nullptr)
    {
        const InPlace items(counted.[:data:]);
        for (long long i = 0; i < static_cast<long long>(counted.[:len:]); ++i)
            free_given(items[static_cast<std::size_t>(i)]);
    }
    free_data(counted);
}

template <typename T>
void free_arm(const T &tagged) noexcept
{
    constexpr auto tag = members_of<T>()[0];
    constexpr auto arms = members_of<T>()[1];
    using Arms = [:std::meta::type_of(arms):];
    std::size_t index = 0;
    template for (constexpr auto arm : members_of<Arms>())
        if (++index == static_cast<unsigned long long>(tagged.[:tag:]))
            free_given(tagged.[:arms:].[:arm:]);
}

template <typename T>
void free_given(const T &value) noexcept
{
    if constexpr ((is_text<T>() || is_bytes<T>()) && !is_tuple<T>())
        free_data(value);
    else if constexpr ((is_list<T>() || is_dict<T>()) && !is_tuple<T>())
        free_items(value);
    else if constexpr (is_tagged<T>())
        free_arm(value);
    else if constexpr (std::is_class_v<T>)
        template for (constexpr auto member : members_of<T>())
        {
            constexpr auto len = len_of<T>(member);
            if constexpr (len != std::meta::info{})
                free_given(Counted{value.[:member:], static_cast<std::size_t>(value.[:len:])});
            else
                free_given(value.[:member:]);
        }
}

} // namespace linkpy::py
