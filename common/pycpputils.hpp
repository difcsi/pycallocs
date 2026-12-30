#pragma once
#include <Python.h>
#include <meta>
#include <type_traits>
#include <string>
#include <stdexcept>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <optional>
#include <utility>
#include <dlfcn.h>
#include "pytagged.hpp"
#include "pyvalue.hpp"

// Everything lives in linkpy::py so a cross-language linkstub TU can include
// this header together with luacpputils.hpp (linkpy::lua) without the
// run_function templates colliding.
namespace linkpy::py {

// Starts the interpreter on first use (defined by the VM template; the
// linkstub does not start it at load time).
void ensure_vm();

// The same, but false if it does not start: why is in `python_start`.
bool try_start_vm();
struct PythonStart
{
    std::string home;    // linkpy_python_home's, else empty
    std::string error;
    bool tried = false;
};
extern PythonStart python_start;

PyObject *import_module(const char *name);
PyObject *import_function(PyObject *module, const char *name);
PyObject *call_function(PyObject *pFunc, PyObject *args);
bool init_py();

// One record per generated trampoline, defined `static` inside it with the
// module and function names it was generated with. The marshaller adds the
// interned Python strings for them on the first call (under the GIL, which
// every marshalling caller holds), so later calls resolve the callable with
// two dictionary lookups instead of a full import.
struct CallSite
{
    const char *module;
    const char *function;
    PyObject *module_name;    // interned, nullptr until the first call
    PyObject *function_name;  // interned, nullptr until the first call
};

// The callable of a call site as a new reference, with a new reference to
// its module in *module_out. It is the live sys.modules entry (imported on
// the first call, or again if something dropped it) and the live attribute,
// so a function rebound by importlib.reload() or a module object replaced in
// sys.modules is what the next call gets. Prints the Python error and throws
// std::runtime_error when the module or the function is missing.
PyObject *resolve_callable(CallSite &site, PyObject **module_out);

// The same, but nullptr with the Python exception set instead of printing it.
PyObject *find_callable(CallSite &site, PyObject **module_out);

// The interned Python string for a struct member's name, one per member for
// the life of the process, made on first use (under the GIL, which every
// marshalling caller holds). An attribute get or set with an interned name
// skips building and hashing a string per field per call.
template <std::meta::info M>
PyObject *field_name()
{
    static PyObject *name = PyUnicode_InternFromString(
        std::define_static_string(std::meta::identifier_of(M)));
    return name;
}

// Wrap a raw C pointer in a pycallocs proxy via allocs.proxy_from_address.
// Returns a NEW reference, or NULL with a Python exception set.
PyObject *proxy_from_c_ptr(const void *ptr);

// The inverse, for by-reference arguments ARRIVING from a Python host: extract
// the raw C address from a pycallocs proxy (allocs.address_of, falling back to
// debug_handle_info for allocs builds predating it). Throws std::runtime_error
// when obj is not a proxy or allocs is unavailable.
void *ptr_from_proxy(PyObject *obj);

// Fixed-size char arrays inside a by-value struct cross as Python bytes. A C
// array cannot be returned or assigned, so the aggregate loop in PyObject_to_T
// fills the member in place: a bytes/bytearray no longer than the array is
// copied in and the remainder is zeroed, which leaves a char[N] NUL-terminated
// for the C side. Only the tail is written to zero: the whole array was not
// cleared beforehand (that cost a 64 KiB memset per call for a full chunk).
template <typename T>
void PyObject_into_array(PyObject *obj, T &dest, const char *field)
{
    using Elem = std::remove_cv_t<std::remove_extent_t<T>>;
    static_assert(std::is_same_v<Elem, char> || std::is_same_v<Elem, unsigned char>
                      || std::is_same_v<Elem, signed char>,
                  "only char arrays cross as bytes");
    const char *buf;
    Py_ssize_t n;
    PyRef encoded;
    if (Bytes bytes; has_bytes(obj, As::Bytes, bytes, encoded))
    {
        if (PyErr_Occurred())
            throw std::runtime_error(std::string("field '") + field + "': " + take_exception(false));
        buf = bytes.data;
        n = static_cast<Py_ssize_t>(bytes.len);
    }
    else if (PyByteArray_Check(obj))
    {
        buf = PyByteArray_AS_STRING(obj);
        n = PyByteArray_GET_SIZE(obj);
    }
    else
    {
        throw std::runtime_error(std::string("field '") + field + "' must be bytes or bytearray");
    }
    if (n > static_cast<Py_ssize_t>(std::extent_v<T>))
    {
        throw std::runtime_error(std::string("field '") + field + "': " + std::to_string(n)
                                 + " bytes do not fit a char[" + std::to_string(std::extent_v<T>) + "]");
    }
    if (n != 0)
        copy_from_c(dest, buf, static_cast<size_t>(n));
    std::memset(reinterpret_cast<char *>(dest) + n, 0, static_cast<size_t>(std::extent_v<T>) - static_cast<size_t>(n));
}

// Whether T's members leave padding bytes between or after them. A by-value
// result with padding is cleared before its members are assigned, so the C
// caller gets zero padding, as it did when the whole struct was
// value-initialised; one without is written entirely by the member loop.
template <typename T>
consteval bool has_padding()
{
    constexpr auto ctx = std::meta::access_context::current();
    std::size_t covered = 0;
    for (auto member : std::meta::nonstatic_data_members_of(^^T, ctx))
    {
        if (std::meta::is_bit_field(member))
            return true;
        covered += std::meta::size_of(member);
    }
    return covered != sizeof(T);
}

// Convert a Python object into a C/C++ value of type T. Defined here (rather
// than in a .cpp) so that every translation unit that instantiates it — in
// particular the runtime-generated linkstub.cpp — can emit the needed code.
// Aggregate/struct types are marshalled field-by-field using C++26 static
// reflection (P2996): each non-static data member is read from the Python
// object's same-named attribute, recursing through PyObject_to_T. This
// replaces the per-struct specializations that would otherwise be needed.
template <typename T>
T PyObject_to_T(PyObject *pValue)
{
    if constexpr (std::is_enum_v<T>)
        return static_cast<T>(PyObject_to_T<std::underlying_type_t<T>>(pValue));
    else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>)
    {
        if (PyLong_Check(pValue))
        {
            if constexpr (std::is_unsigned_v<T>)
                return static_cast<T>(PyLong_AsUnsignedLongLong(pValue));
            else
                return static_cast<T>(PyLong_AsLongLong(pValue));
        }
        else if (PyFloat_Check(pValue))
        {
            return static_cast<T>(PyFloat_AsDouble(pValue));
        }
        else
        {
            throw std::runtime_error("Invalid return type");
        }
    }
    else if constexpr (std::is_same<T, float>::value)
    {
        if (PyLong_Check(pValue))
        {
            return static_cast<float>(PyLong_AsLong(pValue));
        }
        else if (PyFloat_Check(pValue))
        {
            return static_cast<float>(PyFloat_AsDouble(pValue));
        }
        else
        {
            throw std::runtime_error("Invalid return type");
        }
    }
    else if constexpr (std::is_same<T, double>::value)
    {
        if (PyLong_Check(pValue))
        {
            return static_cast<double>(PyLong_AsLong(pValue));
        }
        else if (PyFloat_Check(pValue))
        {
            return PyFloat_AsDouble(pValue);
        }
        else
        {
            throw std::runtime_error("Invalid return type");
        }
    }
    else if constexpr (std::is_same<T, bool>::value)
    {
        return PyObject_IsTrue(pValue);
    }
    else if constexpr (std::is_same<T, std::string>::value)
    {
        return std::string(PyUnicode_AsUTF8(pValue));
    }
    else if constexpr (std::is_aggregate_v<T>)
    {
        // Not value-initialised: the loop below assigns every member (an array
        // member is filled and its tail zeroed by PyObject_into_array), so a
        // zero-fill here would be a second pass over the whole struct. Padding
        // is the exception (has_padding): those bytes are cleared first.
        T result;
        if constexpr (has_padding<T>())
            std::memset(&result, 0, sizeof result);
        if constexpr (is_tuple<T>())
        {
            constexpr Py_ssize_t count = members_of<T>().size();
            if (!PyTuple_Check(pValue) || PyTuple_GET_SIZE(pValue) != count)
                throw std::runtime_error("Invalid return type: not a tuple of " + std::to_string(count));
            Py_ssize_t i = 0;
            template for (constexpr auto member : members_of<T>())
            {
                using FieldT = [:std::meta::type_of(member):];
                PyObject *item = PyTuple_GET_ITEM(pValue, i++);
                if constexpr (std::is_array_v<FieldT>)
                    PyObject_into_array(item, result.[:member:], std::define_static_string(std::meta::identifier_of(member)));
                else
                    result.[:member:] = PyObject_to_T<FieldT>(item);
            }
            return result;
        }
        constexpr auto ctx = std::meta::access_context::current();
        template for (constexpr auto member : std::define_static_array(
                          std::meta::nonstatic_data_members_of(^^T, ctx)))
        {
            constexpr const char *field =
                std::define_static_string(std::meta::identifier_of(member));
            PyObject *attr = PyObject_GetAttr(pValue, field_name<member>());
            if (attr == NULL)
            {
                PyErr_Print();
                throw std::runtime_error(std::string("Missing attribute '") + field + "'");
            }
            using FieldT = [:std::meta::type_of(member):];
            if constexpr (std::is_array_v<FieldT>)
                PyObject_into_array(attr, result.[:member:], field);
            else
                result.[:member:] = PyObject_to_T<FieldT>(attr);
            Py_DECREF(attr);
        }
        return result;
    }
    else
    {
        throw std::runtime_error("Unsupported return type for PyObject_to_T");
    }
}

// A C function and the void *self it takes first.
template <typename T>
consteval bool is_bound()
{
    if constexpr (std::is_class_v<T> && std::is_aggregate_v<T>)
    {
        const auto m = std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::current());
        return m.size() == 2 && std::meta::is_pointer_type(std::meta::type_of(m[0]))
            && std::meta::is_function_type(std::meta::remove_pointer(std::meta::type_of(m[0])))
            && is_self(std::meta::type_of(m[1]));
    }
    else
        return false;
}

// It as a Python callable (pycallback.hpp).
template <typename T>
PyObject *callable(const T &bound);

// Inverse of PyObject_to_T: convert a C/C++ value into a freshly-owned Python
// object (a new reference the caller must Py_DECREF). Aggregates are turned into
// a types.SimpleNamespace whose attributes mirror the struct's fields, so a
// value round-trips: T -> SimpleNamespace(field=...) -> PyObject_to_T<T>.
template <typename T>
PyObject *T_to_PyObject(const T &value)
{
    if constexpr (std::is_enum_v<T>)
        return T_to_PyObject(static_cast<std::underlying_type_t<T>>(value));
    else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>)
    {
        if constexpr (std::is_unsigned_v<T>)
            return PyLong_FromUnsignedLongLong(static_cast<unsigned long long>(value));
        else
            return PyLong_FromLongLong(static_cast<long long>(value));
    }
    else if constexpr (std::is_same<T, float>::value)
    {
        return PyFloat_FromDouble(static_cast<double>(value));
    }
    else if constexpr (std::is_same<T, double>::value)
    {
        return PyFloat_FromDouble(value);
    }
    else if constexpr (std::is_same<T, bool>::value)
    {
        return PyBool_FromLong(value);
    }
    else if constexpr (std::is_same<T, std::string>::value)
    {
        return PyUnicode_FromString(value.c_str());
    }
    else if constexpr (std::is_same_v<T, const char *> || std::is_same_v<T, char *>)
    {
        // A char* FIELD of a by-value struct: the same string mapping a top-level
        // char* argument gets (arg_to_PyObject), NULL included.
        if (value == nullptr) Py_RETURN_NONE;
        PyObject *str = PyUnicode_FromString(InPlace(value).get());
        if (str == nullptr)
        {
            PyErr_Print();
            throw std::runtime_error("T_to_PyObject: char* is not valid UTF-8");
        }
        return str;
    }
    else if constexpr (std::is_array_v<T>)
    {
        // A fixed-size char array crosses whole, as a bytes as long as the
        // array; the struct's own length field, if any, says how much of it
        // means anything. Checked before is_aggregate_v: arrays are aggregates.
        using Elem = std::remove_cv_t<std::remove_extent_t<T>>;
        static_assert(std::is_same_v<Elem, char> || std::is_same_v<Elem, unsigned char>
                          || std::is_same_v<Elem, signed char>,
                      "only char arrays cross as bytes");
        return PyBytes_FromStringAndSize(reinterpret_cast<const char *>(value), std::extent_v<T>);
    }
    else if constexpr (std::is_same_v<T, ::linkpy_object *>)
        return object_from_c(value);
    else if constexpr (std::is_same_v<T, unsigned char *>)
        return adopt(value);
    else if constexpr (is_tuple<T>())
        return tuple_to_python(value);
    else if constexpr (is_bound<T>())
    {
        PyObject *function = callable(value);
        if (function == nullptr)
        {
            PyErr_Print();
            throw std::runtime_error("T_to_PyObject: cannot create a callable");
        }
        return function;
    }
    else if constexpr (is_object<T>())
        return object_to_python(value);
    else if constexpr (is_text<T>())
        return text_to_python(value);
    else if constexpr (is_bytes<T>())
        return bytes_to_python(value);
    else if constexpr (is_list<T>())
        return list_to_python(value);
    else if constexpr (is_dict<T>())
        return dict_to_python(value);
    else if constexpr (is_tagged<T>())
        return tagged_to_python(value);
    else if constexpr (std::is_aggregate_v<T>)
    {
        // types.SimpleNamespace, looked up once per struct type and kept for
        // the process (importing `types` on every crossing cost more than the
        // namespace object itself).
        static PyObject *ns_cls = nullptr;
        if (ns_cls == nullptr)
        {
            PyObject *types = PyImport_ImportModule("types");
            if (types == NULL)
            {
                PyErr_Print();
                throw std::runtime_error("T_to_PyObject: cannot import 'types'");
            }
            ns_cls = PyObject_GetAttrString(types, "SimpleNamespace");
            Py_DECREF(types);
            if (ns_cls == NULL)
            {
                PyErr_Print();
                throw std::runtime_error("T_to_PyObject: no types.SimpleNamespace");
            }
        }
        PyRef obj(PyObject_CallNoArgs(ns_cls));
        if (obj.get() == NULL)
        {
            PyErr_Print();
            throw std::runtime_error("T_to_PyObject: cannot create namespace");
        }

        constexpr auto ctx = std::meta::access_context::current();
        template for (constexpr auto member : std::define_static_array(
                          std::meta::nonstatic_data_members_of(^^T, ctx)))
        {
            if constexpr (is_len(member))
                continue;
            else
            {
                constexpr auto len = len_of<T>(member);
                constexpr const char *field =
                    std::define_static_string(std::meta::identifier_of(member));
                PyRef attr([&] {
                    if constexpr (len != std::meta::info{})
                        return part_to_python(Counted{value.[:member:], static_cast<std::size_t>(value.[:len:])}, field);
                    else
                        return part_to_python(value.[:member:], field);
                }());
                if (PyObject_SetAttr(obj.get(), field_name<member>(), attr.get()) < 0)
                {
                    PyErr_Print();
                    throw std::runtime_error(std::string("T_to_PyObject: cannot set attribute '") + field + "'");
                }
            }
        }
        return Py_NewRef(obj.get());
    }
    else
    {
        throw std::runtime_error("Unsupported type for T_to_PyObject");
    }
}



// Decide, per top-level argument, how a C value becomes a Python object:
//  - char* / const char*  -> Python str (string semantics, NOT a proxy)
//  - any other pointer T*  -> a pycallocs proxy wrapping the pointee, so the
//    object is passed BY REFERENCE and Python writes propagate back into C
//  - everything else       -> the existing by-value T_to_PyObject path
// Returns a NEW reference (caller / PyTuple_SetItem takes ownership).
template <typename T>
PyObject *arg_to_PyObject(const T &value)
{
    if constexpr (std::is_same_v<T, const char *> || std::is_same_v<T, char *>)
    {
        if (value == nullptr) Py_RETURN_NONE;
        PyObject *str = PyUnicode_FromString(InPlace(value).get());
        if (str == nullptr)
        {
            PyErr_Print();
            throw std::runtime_error("arg_to_PyObject: char* is not valid UTF-8");
        }
        return str;
    }
    else if constexpr (std::is_pointer_v<T> && !std::is_same_v<T, ::linkpy_object *>)
    {
        if (value == nullptr) Py_RETURN_NONE;
        PyObject *proxy = proxy_from_c_ptr(value);
        if (proxy == nullptr)
            throw std::runtime_error("arg_to_PyObject: cannot proxy pointer "
                                     "argument (no liballocs type / scalar pointee)");
        return proxy;
    }
    else
    {
        return T_to_PyObject(value);
    }
}

// The arguments of one call as the array the vectorcall protocol takes: slot
// 0 is the one PY_VECTORCALL_ARGUMENTS_OFFSET lets the callee use, the
// references in the rest are owned here and dropped on the way out, whether
// the call returned or an argument's conversion threw.
template <std::size_t N>
struct ArgArray
{
    PyObject *slots[N + 1] = {};
    ~ArgArray()
    {
        for (std::size_t i = 1; i <= N; i++)
            Py_XDECREF(slots[i]);
    }
    PyObject **args() { return slots + 1; }
    ArgArray() = default;
    ArgArray(const ArgArray &) = delete;
    ArgArray &operator=(const ArgArray &) = delete;
};

// Marshal each C argument into the argument array. arg_to_PyObject routes
// pointer arguments through a pycallocs proxy and everything else through the
// reflection-aware T_to_PyObject. The arguments travel by reference from the
// trampoline's own by-value parameters (the C ABI's copy) down to the
// conversion: a 64 KiB struct is not copied again on the way.
template <typename T>
PyObject *pack_arg(std::size_t index, const T &arg)
{
    try
    {
        return arg_to_PyObject(arg);
    }
    catch (const Unconvertible &e)
    {
        throw e.in("argument " + std::to_string(index + 1));
    }
}

template <typename... Args>
static void pack_argv(PyObject **out, const Args &... args)
{
    [[maybe_unused]] std::size_t idx = 0;
    ((out[idx] = pack_arg(idx, args), ++idx), ...);
}

// An argument's part of the end of a call: pyproxy.hpp has one for what is lent.
template <typename T>
void returned(const T &) noexcept {}

// Keeps the Python state of a thread of C's from its first call until it ends,
// and so its threading.local data, which would go with every call otherwise.
struct ThreadState
{
    ThreadState() { PyGILState_Ensure(); }
    ~ThreadState()
    {
        if (!Py_IsInitialized() || PyGILState_GetThisThreadState() == nullptr)
            return;
        PyGILState_Ensure();
        PyGILState_Release(PyGILState_LOCKED);
        PyGILState_Release(PyGILState_UNLOCKED);
    }
    static void keep() { static thread_local ThreadState state; }
};

// Holds the GIL for one trampoline call. The linkstub parks the GIL once the
// interpreter is up (template.cpp), so between calls other Python threads run.
struct GilGuard
{
    PyGILState_STATE state;
    GilGuard()
    {
        const bool first = PyGILState_GetThisThreadState() == nullptr;
        state = PyGILState_Ensure();
        if (first)
            ThreadState::keep();
    }
    ~GilGuard() { PyGILState_Release(state); }
    GilGuard(const GilGuard &) = delete;
    GilGuard &operator=(const GilGuard &) = delete;
};

// Call `function` with C arguments, under the GIL: the last step of a
// trampoline (run_function) and of a function pointer Python returned.
template <typename... Args>
PyObject *call(PyObject *function, const Args &... args)
{
    PyObject *result;
    {
        ArgArray<sizeof...(Args)> argv;
        pack_argv(argv.args(), args...);
        result = PyObject_Vectorcall(function, argv.args(), sizeof...(Args) | PY_VECTORCALL_ARGUMENTS_OFFSET, nullptr);
    }
    (returned(args), ...);
    return result;
}

template <typename... Args>
void call_void(PyObject *function, const Args &... args)
{
    PyRef value(call(function, args...));
    if (value.get() == NULL)
        PyErr_Print();
}

template <typename T, typename... Args>
T call_function(PyObject *function, const Args &... args)
{
    static_assert(!is_tagged<T>(), "a tagged struct goes through call_tagged");
    PyRef value(call(function, args...));
    if (value.get() == NULL)
    {
        PyErr_Print();
        throw std::runtime_error("Failed to call function");
    }
    return PyObject_to_T<T>(value.get());
}

// For a tagged struct: whatever goes wrong, a null `function` with its
// exception set included, is the error tag.
template <typename T, typename... Args>
T call_tagged(PyObject *function, Origin from, const Args &... args) noexcept
{
    try
    {
        PyRef value(function == nullptr ? nullptr : call(function, args...));
        if (value.get() != nullptr)
        {
            const T result = to_tagged<T>(value.get(), from);
            // C has nothing to release.
            if (static_cast<int>(result.[:members_of<T>()[0]:]) == 0)
                close_object(value.get());
            return result;
        }
        print_exception();
    }
    catch (const std::exception &e)
    {
        if (PyErr_Occurred())
            print_exception();
        std::fprintf(stderr, "linkpy: ERROR: %s.%s: %s\n", from.module, from.function, e.what());
    }
    return tagged_error<T>();
}

template <typename... Args>
void run_function_void(CallSite &site, int argc, const Args &... args)
{
    (void) argc;
    ensure_vm();
    GilGuard gil;
#ifdef DEBUG
    std::cout << "Running function " << site.function << " from module " << site.module << " with " << argc << " arguments" << std::endl;
#endif
    PyObject *module = nullptr;
    PyRef function(resolve_callable(site, &module));
    PyRef module_ref(module);
    call_void(function.get(), args...);
}

template <typename T, typename... Args>
T run_function(CallSite &site, int argc, const Args &... args)
{
    (void) argc;
    ensure_vm();
    GilGuard gil;
#ifdef DEBUG
    std::cout << "Running function " << site.function << " from module " << site.module << " with " << argc << " arguments" << std::endl;
#endif
    PyObject *module = nullptr;
    if constexpr (is_tagged<T>())
    {
        PyRef function(find_callable(site, &module));
        PyRef module_ref(module);
        return call_tagged<T>(function.get(), {site.module, site.function}, args...);
    }
    else
    {
        PyRef function(resolve_callable(site, &module));
        PyRef module_ref(module);
        return call_function<T>(function.get(), args...);
    }
}

// ---- calls from a Python host into native code ------------------------------
//
// A hosting Python may export
//
//     void _Py_CallNativeFromPython(void (*thunk)(void *), void *env);
//
// which calls thunk(env) through a frame whose debugger-facing unwind
// information names the calling *Python* frame as its caller, so that a
// backtrace taken in the native callee shows the Python functions that made
// the call rather than the interpreter's C frames (bytecode-keyed unwinding:
// docs/bytecode-unwind-poc). A host binding makes its call through
// call_native(), which uses that entry point when the Python has it and calls
// directly when it has not; the stock CPython has not.

using native_transition_fn = void (*)(void (*)(void *), void *);

// The hosting Python's entry point, or nullptr. Looked up once: a binding
// only ever runs inside the interpreter that loaded it.
inline native_transition_fn native_transition()
{
    static const native_transition_fn fn = reinterpret_cast<native_transition_fn>(
        dlsym(RTLD_DEFAULT, "_Py_CallNativeFromPython"));
    return fn;
}

// Calls f() and returns what it returns. An exception f throws is carried
// back to the caller as an exception_ptr rather than thrown through the
// transition: the frames in between belong to the interpreter (C, and one in
// assembly), which a C++ exception should not be made to cross.
template <typename F>
auto call_native(F &&f) -> std::invoke_result_t<F &>
{
    using R = std::invoke_result_t<F &>;
    const native_transition_fn transition = native_transition();
    if (transition == nullptr)
        return f();

    std::exception_ptr error;
    if constexpr (std::is_void_v<R>)
    {
        struct Call
        {
            std::remove_reference_t<F> *f;
            std::exception_ptr *error;
        } call{&f, &error};
        transition([](void *env) noexcept {
            Call *c = static_cast<Call *>(env);
            try { (*c->f)(); }
            catch (...) { *c->error = std::current_exception(); }
        }, &call);
        if (error)
            std::rethrow_exception(error);
    }
    else
    {
        std::optional<R> result;
        struct Call
        {
            std::remove_reference_t<F> *f;
            std::optional<R> *result;
            std::exception_ptr *error;
        } call{&f, &result, &error};
        transition([](void *env) noexcept {
            Call *c = static_cast<Call *>(env);
            try { c->result->emplace((*c->f)()); }
            catch (...) { *c->error = std::current_exception(); }
        }, &call);
        if (error)
            std::rethrow_exception(error);
        return std::move(*result);
    }
}

} // namespace linkpy::py
