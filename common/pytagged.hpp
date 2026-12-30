#pragma once
#include <Python.h>
#include <meta>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <linkpy_proxies.h>

struct linkpy_object;

// Tagged structs: { enum tag; union arms } returned by a Python function. The
// type of the Python value picks the arm, and an exception is the error tag.
// The linker has checked the declaration (check_signature in dwarfmap.cpp): the
// tags are 0 the error, 1 to N the arms in order and, if there, N+1 no value;
// no two arms take the same Python type.
namespace linkpy::py {

// linkpy.h's typedefs, as types C++ tells from char and size_t.
enum class latin1 : char {};
enum class utf8 : char {};
enum class dict_len : std::size_t {};
enum class data_len : std::size_t {};
using held_self = struct HeldBlock *;

template <typename T>
constexpr bool is_length = (std::is_integral_v<T> && !std::is_same_v<T, bool>) || std::is_same_v<T, data_len>;

// The largest length that fits.
template <typename Length>
constexpr unsigned long long max_length()
{
    if constexpr (std::is_enum_v<Length>)
        return std::numeric_limits<std::underlying_type_t<Length>>::max();
    else
        return std::numeric_limits<Length>::max();
}

// Owns one Python reference for a scope: the marshalling templates hold the
// module, the callable and the result across code that can throw (a
// conversion, a raising function), and every path must give them back.
struct PyRef
{
    PyObject *p;
    explicit PyRef(PyObject *o = nullptr) : p(o) {}
    ~PyRef() { Py_XDECREF(p); }
    PyRef(const PyRef &) = delete;
    PyRef &operator=(const PyRef &) = delete;
    PyObject *get() const { return p; }
};

// The Python function a value came from, for messages.
struct Origin
{
    const char *module;
    const char *function;
    bool result = false;    // what the function returned
};

// Python's allocator for what changes with each call, as C's may be slow (liballocs). For
// use under the GIL.
template <typename T>
struct PyAllocator
{
    using value_type = T;
    PyAllocator() = default;
    template <typename U>
    PyAllocator(const PyAllocator<U> &) {}
    T *allocate(std::size_t n)
    {
        if (void *memory = PyMem_Malloc(n * sizeof(T)); memory != nullptr)
            return static_cast<T *>(memory);
        throw std::bad_alloc();
    }
    void deallocate(T *memory, std::size_t) { PyMem_Free(memory); }
    template <typename U>
    bool operator==(const PyAllocator<U> &) const { return true; }
};

template <typename T, typename... Args>
T *py_new(Args &&...args)
{
    return std::construct_at(PyAllocator<T>().allocate(1), std::forward<Args>(args)...);
}

template <typename T>
void py_delete(T *object)
{
    std::destroy_at(object);
    PyAllocator<T>().deallocate(object, 1);
}

using PyText = std::basic_string<char, std::char_traits<char>, PyAllocator<char>>;
template <typename K, typename V, typename Hash = std::hash<K>>
using PyMap = std::unordered_map<K, V, Hash, std::equal_to<K>, PyAllocator<std::pair<const K, V>>>;

// The address of what C passed: a program alaska compiled may pass a handle.
extern "C" void *alaska_translate(void *ptr) __attribute__((weak));
template <typename T>
T *c_address(T *pointer)
{
    if (reinterpret_cast<std::intptr_t>(pointer) >= 0 || !alaska_translate) return pointer;
    return static_cast<T *>(alaska_translate(const_cast<void *>(static_cast<const void *>(pointer))));
}

// C's memory while it is used where it is. Alaska leaves an object in its place only while
// a handle to it is on the stack, which `pointer` is, whatever the optimiser thinks of it.
template <typename T>
class InPlace
{
    T *pointer;
    T *address;
    void keep() { asm volatile("" : : "r"(&pointer) : "memory"); }

public:
    explicit InPlace(T *from) : pointer(from)
    {
        keep();
        address = c_address(from);
    }
    ~InPlace()
    {
        keep();
        pointer = nullptr;
        keep();
    }
    InPlace(const InPlace &) = delete;
    InPlace &operator=(const InPlace &) = delete;
    T *get() const { return address; }
    T &operator[](std::size_t i) const { return address[i]; }
};

inline void copy_from_c(void *to, const void *from, std::size_t n)
{
    std::memcpy(to, InPlace(static_cast<const char *>(from)).get(), n);
}

// free() as C has it: in a program alaska compiled it is hfree, which takes libc's memory too.
extern "C" void hfree(void *ptr) __attribute__((weak));
inline void free_from_c(void *memory)
{
    hfree != nullptr ? hfree(memory) : std::free(memory);
}

// What pydlfcn.hpp adds in a linkstub that includes it: the handles C has of
// Python objects. All under the GIL but `release`, which C may call at exit.
struct HandleTable
{
    // The object a symbol from dlsym stands for (borrowed), or nullptr if the address is none.
    PyObject *(*behind)(void *address);
    // Give C an object for one call of a C function; `call` starts as nullptr.
    void (*lend)(void *&call, PyObject *object);
    void (*end)(void *call);
    // linkpy_release of an object; false if C has none at the address.
    bool (*release)(void *address);
};
inline const HandleTable *handles = nullptr;

// Print and clear the current exception. Unlike PyErr_Print, SystemExit too.
void print_exception() noexcept;

// Clear the current exception, print it if asked to, and return it as "ValueError: text".
std::string take_exception(bool print);

// Call object.close() if there is one, printing what it raises.
void close_object(PyObject *object) noexcept;

// A C function pointer calling `value`, or taking the next item of it: a new
// closure (pyclosure.hpp), or nullptr with an exception set.
template <typename F>
F make_closure(PyObject *value, Origin from);

template <typename T>
consteval auto members_of()
{
    return std::define_static_array(
        std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current()));
}

template <typename T>
consteval bool is_tagged()
{
    if constexpr (std::is_class_v<T> && std::is_aggregate_v<T>)
    {
        const auto m = std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current());
        return m.size() == 2 && std::meta::is_enum_type(std::meta::type_of(m[0]))
            && std::meta::is_union_type(std::meta::type_of(m[1]));
    }
    else
        return false;
}

template <typename T>
T tagged_error() noexcept
{
    T result;
    std::memset(&result, 0, sizeof result);
    return result;
}

template <typename T>
T tagged_no_value(Origin from) noexcept
{
    T result = tagged_error<T>();
    constexpr auto tag = members_of<T>()[0];
    using Tag = [:std::meta::type_of(tag):];
    using Arms = [:std::meta::type_of(members_of<T>()[1]):];
    constexpr std::size_t none = members_of<Arms>().size() + 1;
    if constexpr (std::meta::enumerators_of(^^Tag).size() == none + 1)
        result.[:tag:] = static_cast<Tag>(none);
    else
        std::fprintf(stderr, "linkpy: ERROR: %s.%s: no arm of its return type takes a Python NoneType\n",
                     from.module, from.function);
    return result;
}

// `value` as the integer type T: false with OverflowError set if it does not fit.
template <typename T>
bool fits_integer(PyObject *value, T &out)
{
    using Limits = std::numeric_limits<T>;
    bool fits;
    if constexpr (std::is_signed_v<T>)
    {
        const long long v = PyLong_AsLongLong(value);
        if (v == -1 && PyErr_Occurred())
            return false;
        fits = v >= Limits::min() && v <= Limits::max();
        out = static_cast<T>(v);
    }
    else
    {
        const unsigned long long v = PyLong_AsUnsignedLongLong(value);
        if (v == static_cast<unsigned long long>(-1) && PyErr_Occurred())
            return false;
        fits = v <= Limits::max();
        out = static_cast<T>(v);
    }
    if (!fits)
        PyErr_Format(PyExc_OverflowError, "Python int %S does not fit a C integer of %zu bytes", value, sizeof(T));
    return fits;
}

// data_of of linkpy_proxies.h, for a proxy that is a text or a body of C's, set by
// pyproxy.hpp once there can be some.
inline int (*proxy_data)(PyObject *object, void **data, std::size_t *len) = nullptr;

// The bytes in a value of Python's.
struct Bytes
{
    const char *data = nullptr;
    std::size_t len = 0;
    bool stays = true;   // as long as the object: not C's memory that is only lent
};

inline bool is_data_proxy(PyObject *value)
{
    void *data;
    std::size_t len;
    return proxy_data != nullptr && proxy_data(value, &data, &len) != LINKPY_NO_DATA;
}

// A dict, or a proxy that names it as its class.
inline bool is_dict_like(PyObject *value)
{
    if (PyDict_Check(value))
        return true;
    if (proxy_data == nullptr)
        return false;
    const int is = PyObject_IsInstance(value, reinterpret_cast<PyObject *>(&PyDict_Type));
    PyErr_Clear();
    return is == 1;
}

inline bool is_text_proxy(PyObject *value)
{
    void *data;
    std::size_t len;
    return proxy_data != nullptr && proxy_data(value, &data, &len)
        && PyObject_IsInstance(value, reinterpret_cast<PyObject *>(&PyUnicode_Type)) == 1;
}

// How C has the characters of text, or that it is none.
enum class As { Bytes, Latin1, Utf8 };
template <typename Data, typename Element = std::remove_const_t<std::remove_pointer_t<Data>>>
constexpr As as = std::is_same_v<Element, latin1> ? As::Latin1 : std::is_same_v<Element, utf8> ? As::Utf8 : As::Bytes;

inline bool is_ascii(const char *data, std::size_t len)
{
    const InPlace in(data);
    unsigned char any = 0;
    for (std::size_t i = 0; i < len; ++i)
        any |= static_cast<unsigned char>(in[i]);
    return any < 0x80;
}

// The data of a real str; with an exception set if it cannot be that.
inline void text_bytes(PyObject *text, As as, Bytes &out, PyRef &encoded)
{
#if PY_VERSION_HEX < 0x030C0000
    if (PyUnicode_READY(text) < 0)
        return;
#endif
    if (as == As::Utf8)
    {
        Py_ssize_t n = 0;
        const char *data = PyUnicode_AsUTF8AndSize(text, &n);
        out = {data, static_cast<std::size_t>(n)};
    }
    else if (PyUnicode_KIND(text) == PyUnicode_1BYTE_KIND)
        out = {reinterpret_cast<const char *>(PyUnicode_1BYTE_DATA(text)), static_cast<std::size_t>(PyUnicode_GET_LENGTH(text))};
    else if (PyObject *latin = PyUnicode_AsLatin1String(text))
    {
        Py_XDECREF(encoded.p);
        encoded.p = latin;
        out = {PyBytes_AS_STRING(latin), static_cast<std::size_t>(PyBytes_GET_SIZE(latin))};
    }
}

// Whether `value` is what C can have as that: bytes or a body of C's, but not for UTF-8, or,
// for text, a str or a text of C's. Then `out` has its data, unless there is an exception.
// `encoded` keeps what has to be made for it.
inline bool has_bytes(PyObject *value, As as, Bytes &out, PyRef &encoded)
{
    if (PyBytes_Check(value) && as != As::Utf8)
    {
        out = {PyBytes_AS_STRING(value), static_cast<std::size_t>(PyBytes_GET_SIZE(value))};
        return true;
    }
    if (PyUnicode_Check(value) && as != As::Bytes)
    {
        text_bytes(value, as, out, encoded);
        return true;
    }
    void *address;
    std::size_t len;
    const int found = proxy_data == nullptr ? LINKPY_NO_DATA : proxy_data(value, &address, &len);
    if (found == LINKPY_NO_DATA)
        return false;
    const bool text = is_text_proxy(value);
    if (text ? as == As::Bytes : as == As::Utf8)
        return false;
    const char *data = static_cast<const char *>(address);
    if (data == nullptr && len != 0)
        PyErr_SetString(PyExc_ReferenceError, "C's memory is gone");
    else if (text && ((found & LINKPY_IS_UTF8) != 0 || as == As::Utf8) && !is_ascii(data, len))
    {
        if ((encoded.p = PyObject_Str(value)) != nullptr)
            text_bytes(encoded.p, as, out, encoded);
    }
    else
        out = {data, len, (found & ~LINKPY_IS_UTF8) == LINKPY_STAYS};
    return true;
}

// The objects whose data C has, by its address, and how often it was given it.
struct LentBytes
{
    PyObject *object;
    std::size_t times;
};
inline std::unordered_map<const void *, LentBytes> &lent_bytes()
{
    static auto *lent = new std::unordered_map<const void *, LentBytes>; // for atexit too
    return *lent;
}

// What C gets without bytes: another object may have its data at an empty one's address.
inline constexpr char no_bytes[1] = "";

// linkpy_release of such data; false if C has none at the address.
inline bool release_bytes(const void *address)
{
    if (address == no_bytes)
        return true;
    const auto lent = lent_bytes().find(address);
    if (lent == lent_bytes().end())
        return false;
    if (--lent->second.times != 0)
        return true;
    PyObject *object = lent->second.object;
    lent_bytes().erase(lent);
    if (Py_IsInitialized())
        Py_DECREF(object);
    return true;
}

// Bytes, or text, and their length: the object's own if C has them as const, until linkpy_release,
// else copied to a malloc()ed buffer that is C's to free.
template <typename Buffer>
bool give_bytes(PyObject *value, Buffer &out)
{
    constexpr auto data = members_of<Buffer>()[0];
    constexpr auto len = members_of<Buffer>()[1];
    using Length = [:std::meta::type_of(len):];
    using Data = [:std::meta::type_of(data):];
    Bytes bytes;
    PyRef encoded;
    if (!has_bytes(value, as<Data>, bytes, encoded) || PyErr_Occurred())
        return false;
    const std::size_t n = bytes.len;
    if (n > max_length<Length>())
    {
        PyErr_Format(PyExc_OverflowError, "the length of %zu bytes does not fit a C integer of %zu bytes",
                     n, sizeof(Length));
        return false;
    }
    if constexpr (std::is_const_v<std::remove_pointer_t<Data>>)
    {
        if (n == 0)
            bytes.data = no_bytes;
        else
        {
            if (!bytes.stays)
            {
                if ((encoded.p = PyBytes_FromStringAndSize(nullptr, static_cast<Py_ssize_t>(n))) == nullptr)
                    return false;
                copy_from_c(PyBytes_AS_STRING(encoded.p), bytes.data, n);
                bytes.data = PyBytes_AS_STRING(encoded.p);
            }
            const auto [lent, first] = lent_bytes().try_emplace(bytes.data, LentBytes{encoded.p != nullptr ? encoded.p : value, 0});
            ++lent->second.times;
            if (first)
                Py_INCREF(lent->second.object);
        }
        out.[:data:] = reinterpret_cast<Data>(bytes.data);
        out.[:len:] = static_cast<Length>(n);
        return true;
    }
    void *copy = std::malloc(n ? n : 1);
    if (copy == nullptr)
    {
        PyErr_NoMemory();
        return false;
    }
    if (n != 0)
        copy_from_c(copy, bytes.data, n);
    out.[:data:] = static_cast<[:std::meta::type_of(data):]>(copy);
    out.[:len:] = static_cast<Length>(n);
    return true;
}

inline bool is_iterable(PyObject *value)
{
    return Py_TYPE(value)->tp_iter != nullptr || PySequence_Check(value);
}

template <typename F>
struct takes_nothing : std::false_type {};
template <typename R>
struct takes_nothing<R (*)()> : std::true_type {};

template <typename Arm>
bool arm_takes(PyObject *value)
{
    if constexpr (std::is_pointer_v<Arm>)
        return PyCallable_Check(value) || (takes_nothing<Arm>::value && is_iterable(value));
    else if constexpr (std::is_same_v<Arm, bool>)
        return PyBool_Check(value);
    else if constexpr (std::is_integral_v<Arm> || std::is_enum_v<Arm>)
        return PyLong_Check(value) && !PyBool_Check(value);
    else if constexpr (std::is_floating_point_v<Arm>)
        return PyFloat_Check(value);
    else if constexpr (std::is_class_v<Arm>)
    {
        Bytes bytes;
        PyRef encoded;
        const bool takes = has_bytes(value, as<typename[:std::meta::type_of(members_of<Arm>()[0]):]>, bytes, encoded);
        PyErr_Clear();
        return takes;
    }
    else
        return false;
}

// Fill the arm from a value it takes; false with an exception set.
template <typename Arm>
bool fill_arm(PyObject *value, Origin from, Arm &out)
{
    if constexpr (std::is_pointer_v<Arm>)
        return (out = make_closure<Arm>(value, from)) != nullptr;
    else if constexpr (std::is_same_v<Arm, bool>)
        out = value == Py_True;
    else if constexpr (std::is_enum_v<Arm>)
    {
        std::underlying_type_t<Arm> v;
        if (!fits_integer(value, v))
            return false;
        out = static_cast<Arm>(v);
    }
    else if constexpr (std::is_integral_v<Arm>)
        return fits_integer(value, out);
    else if constexpr (std::is_floating_point_v<Arm>)
    {
        const double v = PyFloat_AS_DOUBLE(value);
        out = static_cast<Arm>(v);
        if (std::isinf(out) && !std::isinf(v))
        {
            PyErr_Format(PyExc_OverflowError, "Python float %R does not fit a C float", value);
            return false;
        }
    }
    else if constexpr (std::is_class_v<Arm>)
        return give_bytes(value, out);
    return true;
}

// Fill the arm of `result` that takes `value`, if there is one: among the
// function pointers or among the others. A conversion that fails leaves the error tag.
template <bool Functions, typename T>
bool take(PyObject *value, Origin from, T &result)
{
    constexpr auto tag = members_of<T>()[0];
    constexpr auto arms = members_of<T>()[1];
    using Tag = [:std::meta::type_of(tag):];
    using Arms = [:std::meta::type_of(arms):];
    int index = 0;
    bool taken = false;
    template for (constexpr auto arm : members_of<Arms>())
    {
        using Arm = [:std::meta::type_of(arm):];
        ++index;
        if constexpr (std::is_pointer_v<Arm> == Functions)
        {
            if (taken || !arm_takes<Arm>(value))
                continue;
            taken = true;
            if (fill_arm<Arm>(value, from, result.[:arms:].[:arm:]))
                result.[:tag:] = static_cast<Tag>(index);
            else
                print_exception();
        }
    }
    return taken;
}

// The Python value (borrowed) as T, under the GIL.
template <typename T>
T to_tagged(PyObject *value, Origin from) noexcept
{
    if (value == Py_None)
        return tagged_no_value<T>(from);

    T result = tagged_error<T>();
    // bytes are iterable too, but go to their own arm.
    if (!take<false>(value, from, result) && !take<true>(value, from, result))
        std::fprintf(stderr, "linkpy: ERROR: %s.%s: no arm of its return type takes a Python %s\n",
                     from.module, from.function, Py_TYPE(value)->tp_name);
    return result;
}

} // namespace linkpy::py
