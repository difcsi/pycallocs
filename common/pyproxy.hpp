#pragma once
// Structs that C lends to Python by reference: proxies of pycallocs on C's memory
// (linkpy_proxies.h), for pointers to structs in functions made by linkpy_cast or
// returned by Python. The linker has checked the types (lent_refusal in dwarfmap.cpp).
#include <array>
#include <cstddef>
#include <linkpy_proxies.h>
#include "pycpputils.hpp"

namespace linkpy::py {

inline const linkpy_proxies &proxies(const char *what = "by reference")
{
    static const linkpy_proxies *api = nullptr;
    if (api == nullptr)
    {
        // By itself, as PyCapsule_Import does not say why it failed.
        PyRef module(PyImport_ImportModule("allocs"));
        const auto *found = module.get() == nullptr
            ? nullptr : static_cast<const linkpy_proxies *>(PyCapsule_Import("allocs._linkpy", 0));
        if (found == nullptr)
        {
            throw Unconvertible(std::string(what) + " needs the allocs module of pycallocs, run under liballocs ("
                                + take_exception(false) + ")");
        }
        if (found->version != LINKPY_PROXIES_VERSION)
            throw Unconvertible("the allocs module of pycallocs has version " + std::to_string(found->version)
                                + " of its interface for LinkPy, not " + std::to_string(LINKPY_PROXIES_VERSION));
        api = found;
        proxy_data = found->data_of;
    }
    return *api;
}

// What keeps the block that `functions`' linkpy_self points to, a new reference; nullptr if
// there is none, or C has declared a void *self.
template <typename T>
PyObject *hold_self(const T &functions)
{
    if constexpr (std::is_same_v<typename[:std::meta::type_of(members_of<T>().back()):], held_self>)
        if (void *self = functions.[:members_of<T>().back():]; self != nullptr)
            return checked(proxies("linkpy_self").hold(self));
    return nullptr;
}

// What one call from C lends. When it ends, Python keeps copies of what C may free.
class Lending
{
    PyObject *object = nullptr;

public:
    Lending() = default;
    Lending(const Lending &) = delete;
    Lending &operator=(const Lending &) = delete;
    ~Lending() { end(); }
    void end() noexcept
    {
        if (object != nullptr)
            proxies().end(object);
        Py_CLEAR(object);
    }
    PyObject *call()
    {
        if (object == nullptr)
            object = checked(proxies().begin());
        return object;
    }
};

inline PyObject *adopt(unsigned char *block)
{
    if (!Taking::active)
        throw std::runtime_error("Unsupported type for T_to_PyObject");
    if (block == nullptr)
        Py_RETURN_NONE;
    return checked(proxies().adopt(block, -1));
}

// A copy of the T at `address`.
template <typename T>
struct CopyOf
{
    alignas(T) unsigned char bytes[sizeof(T)];
    explicit CopyOf(void *address) { copy_from_c(bytes, address, sizeof(T)); }
    const T &get() const { return *reinterpret_cast<const T *>(bytes); }
};

// Whether pycallocs reads and writes a member of this type by itself.
template <typename T>
constexpr bool is_number = std::is_arithmetic_v<T>;

template <typename T>
constexpr bool is_struct_pointer = std::is_pointer_v<T> && std::is_class_v<std::remove_pointer_t<T>>
    && !std::is_same_v<T, ::linkpy_object *> && !std::is_same_v<T, held_self>;

template <typename T>
consteval linkpy_kind kind_of()
{
    if constexpr (is_tuple<T>())
        return LINKPY_VALUE;
    else if constexpr (is_text<T>())
        return as<typename[:member_type<T, 0>():]> == As::Utf8 ? LINKPY_UTF8 : LINKPY_TEXT;
    else if constexpr (is_bytes<T>())
        return LINKPY_BYTES;
    else if constexpr (is_list<T>())
        return LINKPY_LIST;
    else if constexpr (is_dict<T>())
        return LINKPY_DICT;
    else if constexpr (!std::is_class_v<T> || is_tagged<T>() || is_bound<T>() || is_object<T>())
        return LINKPY_VALUE;
    else
        return LINKPY_MEMBERS;
}

template <typename T>
PyObject *lend_value(void *address, int flags, PyObject *call) noexcept;

// What pycallocs has to know of a struct, or of another type that is converted here.
template <typename T>
struct Shape
{
    static const linkpy_shape value;
};

// The slot of a T at `offset`: a member, an item, a key or a value.
template <typename T>
consteval linkpy_slot slot_of(const char *name, std::size_t offset)
{
    if constexpr (is_number<T>)
        return {name, offset, 0, nullptr};
    else if constexpr (is_struct_pointer<T>)
    {
        using To = std::remove_pointer_t<T>;
        return {name, offset, LINKPY_POINTER | (std::is_const_v<To> ? LINKPY_READONLY : 0), &Shape<std::remove_const_t<To>>::value};
    }
    else
        return {name, offset, 0, &Shape<T>::value};
}

// The type that a member and the linkpy_len after it are together, or the member's own.
template <typename T, std::meta::info Member>
consteval std::meta::info slot_type()
{
    using M = [:std::meta::type_of(Member):];
    if (len_of<T>(Member) != std::meta::info{})
        return ^^Counted<M>;
    return ^^M;
}

template <typename T>
struct Members
{
    static constexpr std::size_t count = [] {
        std::size_t n = 0;
        for (std::meta::info m : members_of<T>())
            n += !is_len(m);
        return n;
    }();
    static constexpr std::array<linkpy_slot, count> slots = [] {
        std::array<linkpy_slot, count> all{};
        std::size_t i = 0;
        template for (constexpr auto member : members_of<T>())
            if constexpr (!is_len(member))
            {
                using Slot = [:slot_type<T, member>():];
                all[i++] = slot_of<Slot>(std::define_static_string(std::meta::identifier_of(member)),
                                         static_cast<std::size_t>(std::meta::offset_of(member).bytes));
            }
        return all;
    }();
};

template <typename T>
struct Items
{
    static constexpr std::array<linkpy_slot, 1> slots{slot_of<T>(nullptr, 0)};
};

template <typename Length>
consteval int length_size()
{
    if constexpr (std::is_enum_v<Length>)
        return length_size<std::underlying_type_t<Length>>();
    else
        return std::is_signed_v<Length> ? -static_cast<int>(sizeof(Length)) : static_cast<int>(sizeof(Length));
}

template <typename T>
consteval linkpy_shape shape_of()
{
    constexpr linkpy_kind kind = kind_of<T>();
    linkpy_shape shape{};
    shape.size = sizeof(T);
    shape.kind = kind;
    if constexpr (kind == LINKPY_VALUE)
        shape.value = lend_value<T>;
    else if constexpr (kind == LINKPY_MEMBERS)
    {
        shape.type = struct_name<T>();
        shape.slots = Members<T>::slots.data();
        shape.slot_count = Members<T>::count;
    }
    else
    {
        constexpr auto data = members_of<T>()[0];
        using Item = std::remove_pointer_t<typename[:std::meta::type_of(data):]>;
        shape.flags = std::is_const_v<Item> ? LINKPY_READONLY : 0;
        shape.data = static_cast<std::size_t>(std::meta::offset_of(data).bytes);
        shape.len = static_cast<std::size_t>(std::meta::offset_of(members_of<T>()[1]).bytes);
        shape.len_size = length_size<typename[:std::meta::type_of(members_of<T>()[1]):]>();
        if constexpr (kind == LINKPY_LIST || kind == LINKPY_DICT)
        {
            using Element = std::remove_const_t<Item>;
            shape.item_size = sizeof(Element);
            if constexpr (kind == LINKPY_DICT)
            {
                shape.type = struct_name<T>();
                shape.slots = Members<Element>::slots.data();
                shape.slot_count = Members<Element>::count;
            }
            else
            {
                shape.slots = Items<Element>::slots.data();
                shape.slot_count = 1;
            }
        }
    }
    return shape;
}

template <typename T>
constinit const linkpy_shape Shape<T>::value = shape_of<T>();

// The Python value of the T at `address`, which is lent if it is a struct.
template <typename T>
PyObject *lend_at(void *address, int flags, PyObject *call)
{
    if constexpr (is_struct_pointer<T>)
    {
        using To = std::remove_pointer_t<T>;
        To *to = CopyOf<T>(address).get();
        if (to == nullptr)
            Py_RETURN_NONE;
        return lend_at<std::remove_const_t<To>>(const_cast<std::remove_const_t<To> *>(to),
                                                std::is_const_v<To> ? LINKPY_READONLY : 0, call);
    }
    else if constexpr (std::is_class_v<T>)
        return checked(proxies().lend(address, &Shape<T>::value, flags, call));
    else
        return checked(T_to_PyObject(CopyOf<T>(address).get()));
}

template <std::meta::info Member>
void *member_at(void *address)
{
    return static_cast<char *>(address) + std::meta::offset_of(Member).bytes;
}

template <typename T>
PyObject *lend_tagged(void *address, int flags, PyObject *call)
{
    constexpr auto arms = members_of<T>()[1];
    using Arms = [:std::meta::type_of(arms):];
    const CopyOf<T> copy(address);
    const auto which = static_cast<unsigned long long>(copy.get().[:members_of<T>()[0]:]);
    PyObject *result = nullptr;
    std::size_t index = 0;
    template for (constexpr auto arm : members_of<Arms>())
        if (++index == which)
            result = lend_at<typename[:std::meta::type_of(arm):]>(member_at<arm>(member_at<arms>(address)), flags, call);
    // The error, no value or a wrong tag.
    return result != nullptr ? result : tagged_to_python(copy.get());
}

template <typename T>
PyObject *lend_tuple(void *address, int flags, PyObject *call)
{
    PyRef result(checked(PyTuple_New(members_of<T>().size())));
    Py_ssize_t i = 0;
    template for (constexpr auto member : members_of<T>())
        PyTuple_SET_ITEM(result.get(), i++, lend_at<typename[:std::meta::type_of(member):]>(member_at<member>(address), flags, call));
    return Py_NewRef(result.get());
}

// For pycallocs: nullptr with an exception set where another function here throws.
template <typename T>
PyObject *lend_value(void *address, int flags, PyObject *call) noexcept
{
    try
    {
        if constexpr (is_tagged<T>())
            return lend_tagged<T>(address, flags, call);
        else if constexpr (is_tuple<T>())
            return lend_tuple<T>(address, flags, call);
        else
            return checked(T_to_PyObject(CopyOf<T>(address).get()));
    }
    catch (const std::exception &e)
    {
        PyErr_SetString(PyExc_ValueError, e.what());
        return nullptr;
    }
}

// A pointer to a struct, or a pointer and its linkpy_len, that a call lends.
template <typename T>
struct ByReference
{
    T value;
    Lending &lending;
};

template <typename T>
PyObject *arg_to_PyObject(const ByReference<T> &lent)
{
    return lend_at<T>(const_cast<T *>(&lent.value), 0, lent.lending.call());
}

// Before the result is converted, which may have some of it in it: at an address that stays.
template <typename T>
void returned(const ByReference<T> &lent) noexcept
{
    lent.lending.end();
}

// The parameters that are arguments in Python: all but the linkpy_lens.
template <typename... Args>
consteval auto arguments_of()
{
    std::array<std::size_t, (std::size_t{!std::is_same_v<Args, data_len>} + ... + 0)> kept{};
    std::size_t i = 0, n = 0;
    ((std::is_same_v<Args, data_len> ? void(++i) : void(kept[n++] = i++)), ...);
    return kept;
}

template <std::size_t I, typename... Args>
consteval bool has_len()
{
    if constexpr (I + 1 < sizeof...(Args))
        return std::is_same_v<Args...[I + 1], data_len>;
    else
        return false;
}

// Parameter I of a function that C calls, for call().
template <std::size_t I, typename... Args>
decltype(auto) argument(void **args, Lending &lending)
{
    using T = Args...[I];
    const T &value = *static_cast<T *>(args[I]);
    if constexpr (has_len<I, Args...>())
        return ByReference<Counted<T>>{{value, static_cast<std::size_t>(*static_cast<data_len *>(args[I + 1]))}, lending};
    else if constexpr (is_struct_pointer<T>)
        return ByReference<T>{value, lending};
    else
        return (value);
}

} // namespace linkpy::py
