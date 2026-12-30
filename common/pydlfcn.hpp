#pragma once
// Python modules through dlopen, dlsym and linkpy_cast (linkpy_dlfcn.h).
// Included by a linkstub only if a stub header includes that.
#include <algorithm>
#include <atomic>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "pyclosure.hpp"
#include "pyobject.hpp"

namespace linkpy::py {

// A type for linkpy_cast, and what makes a function pointer of it.
struct Cast
{
    const char *name;
    void *(*make)(PyObject *callable, Origin from);
};

// The types in the stub headers, up to one without a name (defined by the linkstub).
const Cast *casts();

// This thread's error, until dlerror() gives it. Plain memory, as atexit
// handlers run after the thread's destructors.
struct DlError
{
    bool unread;
    char text[1024];
};
inline thread_local DlError dl_error;

inline std::nullptr_t dl_failed(const std::string &text)
{
    dl_error.unread = true;
    std::snprintf(dl_error.text, sizeof dl_error.text, "%s", text.c_str());
    return nullptr;
}

// What dlsym returns for something callable: a function to be cast, which
// aborts when it is called.
struct Symbol
{
    ffi_closure *closure = nullptr;
    void *code = nullptr;
    std::string name;

    static void called(ffi_cif *, void *, void **, void *symbol)
    {
        std::fprintf(stderr, "linkpy: ERROR: %s was called without linkpy_cast\n", static_cast<Symbol *>(symbol)->name.c_str());
        std::abort();
    }

    static Symbol *make(std::string name)
    {
        static ffi_cif cif;
        static const bool ok = ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 0, &ffi_type_void, nullptr) == FFI_OK;
        auto *symbol = new Symbol{.name = std::move(name)};
        symbol->closure = static_cast<ffi_closure *>(ffi_closure_alloc(sizeof(ffi_closure), &symbol->code));
        if (ok && symbol->closure != nullptr
            && ffi_prep_closure_loc(symbol->closure, &cif, called, symbol, symbol->code) == FFI_OK)
            return symbol;
        destroy(symbol);
        return nullptr;
    }

    static void destroy(Symbol *symbol)
    {
        if (symbol != nullptr && symbol->closure != nullptr)
            ffi_closure_free(symbol->closure);
        delete symbol;
    }
};

struct TextHash
{
    std::size_t operator()(const PyText &text) const { return std::hash<std::string_view>()(text); }
};

// Why an address in C's hands is valid: a module until its last dlclose, a
// function's result until its last linkpy_release, a call of a C function for
// its arguments. It also keeps all that was
// looked up through it.
struct Owner
{
    std::size_t uses = 0;
    std::vector<void *, PyAllocator<void *>> keeps{};
};

// An address that C has: a function to cast if the object is callable, else
// the object's own.
struct Handle
{
    PyObject *object;
    Symbol *symbol;
    PyText module, function;     // where it came from
    bool result;                 // of the function
    std::vector<Owner *, PyAllocator<Owner *>> owners{};
    PyMap<PyText, void *, TextHash> found{};   // the last symbol of each name

    Handle(PyObject *object, Symbol *symbol, Origin from)
        : object(object), symbol(symbol), module(from.module), function(from.function), result(from.result) {}
    std::string function_name() const { return std::string(function.c_str()) + (result ? "()" : ""); }

    // The end of a long one: C may go from object to object without end.
    std::string name() const
    {
        const std::string all = (module.empty() ? "" : std::string(module) + ".") + function_name();
        return all.size() <= 200 ? all : "..." + all.substr(all.size() - 197);
    }
};

// All handles, by address. The GIL guards it; never destroyed, as C may use
// it while the process exits.
struct Registry
{
    PyMap<void *, Handle> handles;
    PyMap<PyObject *, void *> symbols;    // of callables
    PyMap<void *, Owner *> modules;
    PyMap<void *, Owner *> results;
    bool has_none = false;      // for good: C gets it often
    static inline std::atomic<bool> used = false;

    static Registry &get()
    {
        static auto *registry = new Registry;
        return *registry;
    }

    Handle *find(void *address)
    {
        const auto it = handles.find(address);
        return it == handles.end() ? nullptr : &it->second;
    }

    // `object` as an address, kept by `owners`; nullptr if there is no memory for a function.
    void *add(PyObject *object, Origin from, std::span<Owner *const> owners, bool as_symbol)
    {
        void *address = object;
        Symbol *symbol = nullptr;
        if (as_symbol)
        {
            if (const auto it = symbols.find(object); it != symbols.end())
                address = it->second;
            else if ((symbol = Symbol::make(Handle(object, nullptr, from).name())) == nullptr)
                return nullptr;
            else
                symbols.emplace(object, address = symbol->code);
        }
        if (handles.try_emplace(address, object, symbol, from).second)
            Py_INCREF(object);
        used = true;
        keep(address, owners);
        return address;
    }

    void keep(void *address, std::span<Owner *const> owners)
    {
        Handle &handle = handles.at(address);
        for (Owner *owner : owners)
            if (std::ranges::find(handle.owners, owner) == handle.owners.end())
            {
                handle.owners.push_back(owner);
                owner->keeps.push_back(address);
            }
    }

    // One more use of `object` in `all`, the modules or the results.
    void *use(PyMap<void *, Owner *> &all, PyObject *object, Origin from)
    {
        Owner *&owner = all[object];
        if (owner == nullptr)
        {
            owner = new_owner();
            add(object, from, {&owner, 1}, false);
        }
        ++owner->uses;
        return object;
    }

    // One less; false if there is none.
    bool unuse(PyMap<void *, Owner *> &all, void *address)
    {
        const auto it = all.find(address);
        if (it == all.end())
            return false;
        if (Owner *owner = it->second; --owner->uses == 0)
        {
            all.erase(it);
            drop(owner);
        }
        return true;
    }

    static Owner *new_owner() { return py_new<Owner>(); }

    void *none()
    {
        if (!std::exchange(has_none, true))
        {
            Owner *owner = new_owner();
            add(Py_None, {"", "None"}, {&owner, 1}, false);
        }
        return Py_None;
    }

    // Drop `owner` and what only it kept.
    void drop(Owner *owner)
    {
        std::vector<PyObject *, PyAllocator<PyObject *>> objects;
        objects.reserve(owner->keeps.size());
        for (void *address : owner->keeps)
        {
            const auto it = handles.find(address);
            std::erase(it->second.owners, owner);
            if (!it->second.owners.empty())
                continue;
            if (it->second.symbol != nullptr)
                symbols.erase(it->second.object);
            Symbol::destroy(it->second.symbol);
            objects.push_back(it->second.object);
            handles.erase(it);
        }
        py_delete(owner);
        // Last, as this may run Python code that comes back here.
        for (PyObject *object : objects)
            Py_DECREF(object);
    }
};

// Whether two lookups gave the same: a method is a new object each time.
inline bool same_object(PyObject *a, PyObject *b)
{
    if (a == b)
        return true;
    static PyTypeObject *const wrapper = Py_TYPE(PyObject_GetAttrString(Py_None, "__str__"));
    if (Py_TYPE(a) != Py_TYPE(b) || (!PyMethod_Check(a) && !PyCFunction_Check(a) && Py_TYPE(a) != wrapper))
        return false;
    const int equal = PyObject_RichCompareBool(a, b, Py_EQ);
    PyErr_Clear();
    return equal == 1;
}

inline void *open_module(const char *file)
{
    file = c_address(file);
    const std::string name(file, std::strlen(file) - std::strlen(".py"));
    if (name.contains('/'))
        return dl_failed(std::string(file) + ": a Python module is opened by its name, not by a path");
    if (!try_start_vm())
        return dl_failed(std::string(file) + ": Python does not start: " + python_start.error);
    if (!Py_IsInitialized())
        return dl_failed(std::string(file) + ": Python is not running");
    GilGuard gil;
    PyRef module(import_module(name.c_str()));
    if (module.get() == nullptr)
        return dl_failed(take_exception(true));
    Registry &registry = Registry::get();
    return registry.use(registry.modules, module.get(), {"", name.c_str()});
}

inline int close_module(void *address)
{
    if (address == nullptr)
        return -1;
    Registry &registry = Registry::get();
    if (!Py_IsInitialized())
        return 0;
    GilGuard gil;
    if (registry.unuse(registry.modules, address))
        return 0;
    const Handle *handle = registry.find(address);
    dl_failed((handle == nullptr ? "the handle" : handle->name()) + " was not opened with dlopen");
    return -1;
}

inline void *find_symbol(void *address, const char *name)
{
    if (address == nullptr)
        return nullptr;
    name = c_address(name);
    if (!Py_IsInitialized())
        return dl_failed(std::string(name) + ": Python is not running");
    GilGuard gil;
    Registry &registry = Registry::get();
    const Handle *handle = registry.find(address);
    if (handle == nullptr)
        return dl_failed(std::string(name) + ": the handle was closed");
    PyRef outer(Py_NewRef(handle->object));
    PyRef object(PyObject_GetAttrString(outer.get(), name));
    if (object.get() == nullptr)
        return dl_failed(take_exception(!PyErr_ExceptionMatches(PyExc_AttributeError)));
    // Looking it up may have run Python code.
    Handle *of = registry.find(address);
    if (of == nullptr)
        return dl_failed(std::string(name) + ": the handle was closed");
    void *&last = of->found[name];
    if (const Handle *before = registry.find(last); before != nullptr && same_object(before->object, object.get()))
        registry.keep(last, of->owners);
    else
        last = registry.add(object.get(), {of->name().c_str(), name}, of->owners, PyCallable_Check(object.get()));
    return last != nullptr ? last : dl_failed(std::string(name) + ": libffi cannot make a function");
}

template <typename F>
void *cast_to(PyObject *callable, Origin from)
{
    return ClosureMaker<F>::make(callable, from, false);
}

inline void *cast_symbol(void *address, const char *type)
{
    if (address == nullptr)
        return dl_error.unread ? nullptr : dl_failed("linkpy_cast: NULL is no symbol");
    const Cast *cast = casts();
    while (cast->name != nullptr && std::strcmp(cast->name, type) != 0)
        ++cast;
    if (cast->name == nullptr)
        return dl_failed(std::string(type) + " is not a function typedef of a stub header");
    if (!Py_IsInitialized())
        return dl_failed("linkpy_cast: Python is not running");
    GilGuard gil;
    const Handle *handle = Registry::get().find(address);
    if (handle == nullptr)
        return dl_failed("linkpy_cast: not a symbol or object of LinkPy's");
    if (!PyCallable_Check(handle->object))
        return dl_failed(std::string("TypeError: '") + Py_TYPE(handle->object)->tp_name + "' object is not callable");
    void *function = cast->make(handle->object, {handle->module.c_str(), handle->function_name().c_str()});
    return function != nullptr ? function : dl_failed(take_exception(false));
}

inline const HandleTable handle_table{
    .behind = [](void *address) -> PyObject * {
        const Handle *handle = Registry::get().find(address);
        return handle == nullptr ? nullptr : handle->object;
    },
    .lend = [](void *&call, PyObject *object) {
        if (call == nullptr)
            call = Registry::new_owner();
        Owner *owner = static_cast<Owner *>(call);
        Registry::get().add(object, {"", "an argument"}, {&owner, 1}, false);
    },
    .end = [](void *call) { Registry::get().drop(static_cast<Owner *>(call)); },
    .release = [](void *address) {
        Registry &registry = Registry::get();
        if (address == Py_None && registry.has_none)
            return true;
        const auto of = registry.results.find(address);
        if (of == registry.results.end() || !Py_IsInitialized())
            return of != registry.results.end();
        if (of->second->uses == 1)
            RaiseScope::keep(static_cast<PyObject *>(address));
        return registry.unuse(registry.results, address);
    },
};
// When the linkstub is loaded, before Python can call C.
static const bool handles_set = (handles = &handle_table) != nullptr;

template <typename R>
R give_object(PyObject *value, Origin from)
{
    if (value == nullptr)
        return dl_failed(take_exception(true));
    Registry &registry = Registry::get();
    if (value == Py_None)
        return static_cast<R>(registry.none());
    return static_cast<R>(registry.use(registry.results, value, {from.module, from.function, true}));
}

} // namespace linkpy::py

extern "C" int linkpy_python_home(const char *home)
{
    using namespace linkpy::py;
    if (python_start.tried)
    {
        dl_failed("linkpy_python_home: Python has started already");
        return -1;
    }
    python_start.home = InPlace(home).get();
    return 0;
}
extern "C" void *linkpy_module_open(const char *name) { return linkpy::py::open_module(name); }
extern "C" int linkpy_module_close(void *handle) { return linkpy::py::close_module(handle); }
extern "C" void *linkpy_symbol(void *handle, const char *name) { return linkpy::py::find_symbol(handle, name); }

extern "C" void *linkpy_cast_symbol(void *symbol, const char *type) { return linkpy::py::cast_symbol(symbol, type); }

extern "C" int linkpy_is_handle(void *handle)
{
    using namespace linkpy::py;
    if (handle == nullptr)
        return dl_error.unread;
    if (!Registry::used)
        return false;
    if (!Py_IsInitialized())
        return Registry::get().find(handle) != nullptr;
    GilGuard gil;
    return Registry::get().find(handle) != nullptr;
}

extern "C" char *linkpy_error()
{
    using linkpy::py::dl_error;
    if (!dl_error.unread)
        return nullptr;
    dl_error.unread = false;
    return dl_error.text;
}
