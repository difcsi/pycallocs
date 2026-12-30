#pragma once
// Function pointers for C made from Python objects, each a libffi closure.
// Included by a linkstub only if one of its functions returns such a pointer.
#include <ffi.h>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>
#include "pycpputils.hpp"
#include "pyproxy.hpp"

namespace linkpy::py {

template <typename T>
ffi_type *ffi_type_of();

template <typename T>
ffi_type *ffi_struct(std::vector<ffi_type *> elements)
{
    static std::vector<ffi_type *> kept = [&] { elements.push_back(nullptr); return elements; }();
    static ffi_type type{0, 0, FFI_TYPE_STRUCT, kept.data()};
    return &type;
}

// libffi has no unions. One passed in registers goes in floating-point ones
// only if all of it is floating-point, else in integer ones.
template <typename T>
ffi_type *ffi_union()
{
    bool all_double = true, all_float = true;
    template for (constexpr auto member : members_of<T>())
    {
        using M = [:std::meta::type_of(member):];
        all_double = all_double && std::is_same_v<M, double>;
        all_float = all_float && std::is_same_v<M, float>;
    }
    ffi_type *unit = all_double         ? &ffi_type_double
                   : all_float          ? &ffi_type_float
                   : alignof(T) == 8    ? &ffi_type_uint64
                   : alignof(T) == 4    ? &ffi_type_uint32
                   : alignof(T) == 2    ? &ffi_type_uint16
                                        : &ffi_type_uint8;
    return ffi_struct<T>(std::vector<ffi_type *>(sizeof(T) / unit->size, unit));
}

template <typename T>
ffi_type *ffi_type_of()
{
    if constexpr (std::is_void_v<T>)
        return &ffi_type_void;
    else if constexpr (std::is_enum_v<T>)
        return ffi_type_of<std::underlying_type_t<T>>();
    else if constexpr (std::is_integral_v<T>)
    {
        constexpr bool s = std::is_signed_v<T>;
        return sizeof(T) == 1   ? (s ? &ffi_type_sint8 : &ffi_type_uint8)
               : sizeof(T) == 2 ? (s ? &ffi_type_sint16 : &ffi_type_uint16)
               : sizeof(T) == 4 ? (s ? &ffi_type_sint32 : &ffi_type_uint32)
                                : (s ? &ffi_type_sint64 : &ffi_type_uint64);
    }
    else if constexpr (std::is_same_v<T, float>)
        return &ffi_type_float;
    else if constexpr (std::is_same_v<T, double>)
        return &ffi_type_double;
    else if constexpr (std::is_same_v<T, long double>)
        return &ffi_type_longdouble;
    else if constexpr (std::is_pointer_v<T>)
        return &ffi_type_pointer;
    else if constexpr (std::is_array_v<T>)
        return ffi_struct<T>(std::vector<ffi_type *>(std::extent_v<T>, ffi_type_of<std::remove_extent_t<T>>()));
    else if constexpr (std::is_union_v<T>)
        return ffi_union<T>();
    else
    {
        std::vector<ffi_type *> elements;
        template for (constexpr auto member : members_of<T>())
        {
            using M = [:std::meta::type_of(member):];
            elements.push_back(ffi_type_of<M>());
        }
        return ffi_struct<T>(std::move(elements));
    }
}

// The C side of a function type, prepared once.
template <typename R, typename... Args>
struct CallInterface
{
    ffi_cif cif;
    ffi_type *args[sizeof...(Args) + 1] = {ffi_type_of<Args>()..., nullptr};
    bool ok;

    CallInterface()
    {
        ffi_type *ret = ffi_type_of<R>();
        ok = ffi_prep_cif(&cif, FFI_DEFAULT_ABI, sizeof...(Args), ret, args) == FFI_OK;
        if constexpr (!std::is_void_v<R>)
            ok = ok && ret->size == sizeof(R);
        std::size_t i = 0;
        ((ok = ok && args[i++]->size == sizeof(Args)), ...);
    }
};

// Where a closure or handle came from, for messages: its own copy, as it may
// outlive what it was made from.
struct OwnOrigin
{
    PyText module;
    PyText function;
    OwnOrigin(Origin from) : module(from.module), function(from.function) {}
    Origin get() const { return {module.c_str(), function.c_str()}; }
};

// Alaska passes a function pointer it does not know addresses, from which the memory may
// move away. One of functions that lend, or that Python holds memory for, gets handles.
extern "C" void alaska_add_handle_callee(void *fn) __attribute__((weak));
extern "C" void alaska_remove_handle_callee(void *fn) __attribute__((weak));

// Whether there is a linkpy_self in a T, not behind a pointer.
template <typename T>
consteval bool has_held_self()
{
    if constexpr (std::is_same_v<T, held_self>)
        return true;
    else if constexpr (std::is_class_v<T> || std::is_union_v<T>)
    {
        bool found = false;
        template for (constexpr auto member : members_of<T>())
            found = found || has_held_self<std::remove_cv_t<typename[:std::meta::type_of(member):]>>();
        return found;
    }
    else
        return false;
}

struct Closure
{
    ffi_closure *closure = nullptr;
    void *code = nullptr;
    PyObject *object = nullptr;   // what Python returned, to be closed; not for a cast
    PyObject *target = nullptr;   // the callable, or the iterator over object
    bool iterates = false;
    bool ended = false;
    bool takes_handles = false;
    bool of_handle = false;       // not C's to release
    std::shared_ptr<const OwnOrigin> from;
};

// The closures C holds, by address. The GIL guards it; never destroyed, as C
// may release one while the process exits.
inline PyMap<void *, Closure *> &closures()
{
    static auto *all = new PyMap<void *, Closure *>;
    return *all;
}

template <typename R>
R next_item(Closure &c, PyObject *iterator, Origin from) noexcept
{
    PyRef item(c.ended ? nullptr : PyIter_Next(iterator));
    if (item.get() == Py_None)
    {
        std::fprintf(stderr, "linkpy: ERROR: %s.%s: an item is None\n", from.module, from.function);
        return tagged_error<R>();
    }
    if (item.get() != nullptr)
        return to_tagged<R>(item.get(), from);
    if (PyErr_Occurred())
    {
        print_exception();
        return tagged_error<R>();
    }
    c.ended = true;
    return tagged_no_value<R>(from);
}

// What a Python function returned, or nullptr with its exception set, as an
// object C holds until linkpy_release (pydlfcn.hpp).
template <typename R>
R give_object(PyObject *value, Origin from);

// The same as a function of the type R, a function pointer.
template <typename R>
R give_function(PyObject *value, Origin from);

template <typename R>
constexpr bool is_function_pointer = std::is_pointer_v<R> && std::is_function_v<std::remove_pointer_t<R>>;

// The same as a struct of its methods, of which R is a pointer.
template <typename R>
R give_methods(PyObject *value, Origin from);

template <typename T>
consteval bool only_functions()
{
    template for (constexpr auto member : members_of<T>())
        if (!is_function_pointer<typename[:std::meta::type_of(member):]>)
            return false;
    return !members_of<T>().empty();
}

// Whether T is a pointer to a struct of methods.
template <typename T>
consteval bool is_method_pointer()
{
    using Struct = std::remove_cv_t<std::remove_pointer_t<T>>;
    if constexpr (std::is_pointer_v<T> && std::is_class_v<Struct> && requires { sizeof(Struct); })
        return only_functions<Struct>();
    else
        return false;
}

template <typename R>
R give(PyObject *value, Origin from)
{
    if constexpr (is_function_pointer<R>)
        return give_function<R>(value, from);
    else if constexpr (is_method_pointer<R>())
        return give_methods<R>(value, from);
    else
        return give_object<R>(value, from);
}

template <typename R, typename... Args>
R call_for_object(PyObject *target, Origin from, const Args &... args)
{
    try
    {
        PyRef value(call(target, args...));
        return give<R>(value.get(), from);
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "linkpy: ERROR: %s.%s: %s\n", from.module, from.function, e.what());
        PyErr_SetString(PyExc_TypeError, e.what());
        return give<R>(nullptr, from);
    }
}

// One call from C.
template <typename R, typename... Args>
R enter(Closure &c, PyObject *target, Origin from, const Args &... args)
{
    if constexpr (std::is_same_v<R, ::linkpy_object *> || is_function_pointer<R> || is_method_pointer<R>())
        return call_for_object<R>(target, from, args...);
    else if constexpr (is_tagged<R>())
    {
        if constexpr (sizeof...(Args) == 0)
            if (c.iterates)
                return next_item<R>(c, target, from);
        return call_tagged<R>(target, from, args...);
    }
    else
        return call_function<R>(target, args...);
}

template <typename R, typename... Args, std::size_t... I>
void closure_call(Closure &c, void *ret, void **args, std::index_sequence<I...>)
{
    // C may release the function while it runs.
    PyRef target(Py_NewRef(c.target));
    const std::shared_ptr<const OwnOrigin> from = c.from;
    [[maybe_unused]] static constexpr auto kept = arguments_of<Args...>();
    [[maybe_unused]] Lending lending;
    if constexpr (std::is_void_v<R>)
        call_void(target.get(), argument<kept[I], Args...>(args, lending)...);
    else
    {
        R result = enter<R>(c, target.get(), from->get(), argument<kept[I], Args...>(args, lending)...);
        // libffi wants a small integer widened to a register.
        if constexpr ((std::is_integral_v<R> || std::is_enum_v<R>) && sizeof(R) < sizeof(ffi_arg))
            *static_cast<ffi_arg *>(ret) = static_cast<ffi_arg>(result);
        else
            std::memcpy(ret, &result, sizeof result);
    }
}

template <typename R, typename... Args>
void closure_entry(ffi_cif *, void *ret, void **args, void *user) noexcept
{
    GilGuard gil;
    closure_call<R, Args...>(*static_cast<Closure *>(user), ret, args,
                             std::make_index_sequence<arguments_of<Args...>().size()>());
}

inline void destroy(Closure *c)
{
    Py_XDECREF(c->target);
    Py_XDECREF(c->object);
    if (c->takes_handles)
        alaska_remove_handle_callee(c->code);
    if (c->closure != nullptr)
        ffi_closure_free(c->closure);
    py_delete(c);
}

template <typename F>
struct ClosureMaker;

template <typename R, typename... Args>
struct ClosureMaker<R (*)(Args...)>
{
    // `iterable`: whether a function without parameters takes the items of a
    // value that has some, and linkpy_release closes the value.
    static void *make(PyObject *value, Origin from, bool iterable)
    {
        static CallInterface<R, Args...> interface;
        if (!interface.ok)
        {
            PyErr_SetString(PyExc_RuntimeError, "libffi cannot describe this function type");
            return nullptr;
        }
        Closure *c = py_new<Closure>();
        c->object = iterable ? Py_NewRef(value) : nullptr;
        c->from = std::allocate_shared<const OwnOrigin>(PyAllocator<OwnOrigin>(), from);
        c->iterates = iterable && sizeof...(Args) == 0 && is_iterable(value);
        c->target = c->iterates ? PyObject_GetIter(value) : Py_NewRef(value);
        if (c->target == nullptr)
        {
            destroy(c);
            return nullptr;
        }
        c->closure = static_cast<ffi_closure *>(ffi_closure_alloc(sizeof(ffi_closure), &c->code));
        if (c->closure == nullptr
            || ffi_prep_closure_loc(c->closure, &interface.cif, closure_entry<R, Args...>, c, c->code) != FFI_OK)
        {
            destroy(c);
            PyErr_SetString(PyExc_MemoryError, "libffi cannot make a closure");
            return nullptr;
        }
        if constexpr ((is_struct_pointer<Args> || ...) || (std::is_same_v<Args, data_len> || ...) || (has_held_self<Args>() || ...))
            if (alaska_add_handle_callee != nullptr)
            {
                alaska_add_handle_callee(c->code);
                c->takes_handles = true;
            }
        closures().emplace(c->code, c);
        return c->code;
    }
};

template <typename F>
F make_closure(PyObject *value, Origin from)
{
    return reinterpret_cast<F>(ClosureMaker<F>::make(value, from, true));
}

// The end of a function that a handle has.
inline void drop_function(void *address)
{
    const auto it = closures().find(address);
    Closure *c = it->second;
    closures().erase(it);
    destroy(c);
}

// linkpy_release; false for an address C did not get to release.
inline bool release(void *address)
{
    if (release_bytes(address))
        return true;
    const auto it = closures().find(address);
    if (it == closures().end() || it->second->of_handle)
        return handles != nullptr && handles->release(address);
    if (!Py_IsInitialized())
        return true;
    Closure *c = it->second;
    closures().erase(it);
    if (c->object != nullptr)
        close_object(c->object);
    destroy(c);
    return true;
}

} // namespace linkpy::py

extern "C" void linkpy_release(void (*fn)(void))
{
    using namespace linkpy::py;
    if (fn == nullptr)
        return;
    std::optional<GilGuard> gil;
    if (Py_IsInitialized())
        gil.emplace();
    if (!release(reinterpret_cast<void *>(fn)))
        std::fprintf(stderr, "linkpy: ERROR: linkpy_release: not something LinkPy returned\n");
}
