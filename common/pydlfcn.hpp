#pragma once
// Python modules through dlopen, dlsym and linkpy_cast (linkpy_dlfcn.h), and the types
// that dlsym takes from their headers.
// Included by a linkstub only if a stub header includes that.
#include <dlfcn.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "linkpy_types.h"
#include "pyclosure.hpp"
#include "pymethods.hpp"
#include "pyobject.hpp"

namespace linkpy::py {

// A type of the program's stub headers, and what makes a function pointer of it, or a
// struct of methods.
struct Type
{
    const char *name;           // the typedef's, for linkpy_cast; "" for a type without one
    const char *description;    // as in a type library
    const char *type;           // in C++, for messages
    void *(*make)(PyObject *object, Origin from);
    std::size_t methods;        // in a struct, 0 for a function
};

// A name that the program's stub headers declare for dlsym.
struct ProgramName
{
    const char *module;
    linkpy_declared declared;
};

// Defined by the linkstub, up to one without a description, and without a module.
const Type *types();
const ProgramName *program_names();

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
        std::fprintf(stderr, "linkpy: ERROR: %s was called, but has no type: no header of its module declares it, and it was not cast with linkpy_cast\n",
                     static_cast<Symbol *>(symbol)->name.c_str());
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

// A module that C has open.
struct Module
{
    Owner *owner = nullptr;
    PyText name{}, file{};      // file: of the type library
    void *library = nullptr;
    const linkpy_declared *names = nullptr;     // in the library
    bool strict = false;        // opened with RTLD_NOW: every function has a type
};

// A callable, as a function of a type or, with nullptr, as one to cast.
struct SymbolKey
{
    PyObject *object;
    const Type *type;
    bool operator==(const SymbolKey &) const = default;
};
struct SymbolHash
{
    std::size_t operator()(const SymbolKey &key) const
    {
        return std::hash<const void *>()(key.object) ^ std::hash<const void *>()(key.type) << 1;
    }
};

// An address that C has: a function if the object is callable, else the object's own.
struct Handle
{
    PyObject *object;
    Symbol *symbol;              // a function to cast
    const Type *type = nullptr;  // a symbol that is a function of that type
    bool has_function = false;   // a closure of closures()
    std::size_t methods = 0;     // in the struct of them that it is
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
    PyMap<SymbolKey, void *, SymbolHash> symbols;
    PyMap<void *, Module> modules;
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
    // `made`: of `type`.
    void *add(PyObject *object, Origin from, std::span<Owner *const> owners, bool as_symbol, const Type *type = nullptr,
              void *made = nullptr)
    {
        void *address = object;
        Symbol *symbol = nullptr;
        if (as_symbol)
        {
            if (const auto it = symbols.find({object, type}); it != symbols.end())
                address = it->second;
            else
            {
                if (type != nullptr)
                    address = made;
                else
                    address = (symbol = Symbol::make(Handle(object, nullptr, from).name())) != nullptr ? symbol->code : nullptr;
                if (address == nullptr)
                    return nullptr;
                symbols.emplace(SymbolKey{object, type}, address);
            }
        }
        if (const auto [it, added] = handles.try_emplace(address, object, symbol, from); added)
        {
            it->second.type = type;
            Py_INCREF(object);
            if (type != nullptr)
                has_functions(it->second, address, type->methods);
        }
        used = true;
        keep(address, owners);
        return address;
    }

    // The function or the struct of `methods` at `address` ends with the handle.
    void has_functions(Handle &handle, void *address, std::size_t methods)
    {
        handle.has_function = methods == 0;
        handle.methods = methods;
        if (methods == 0)
            closures().at(address)->of_handle = true;
        // Handles stay where they are when others are added.
        for (void *method : methods_at(address, methods))
        {
            const Closure *c = closures().at(method);
            Handle &own = handles.try_emplace(method, c->target, nullptr, c->from->get()).first->second;
            Py_INCREF(c->target);
            has_functions(own, method, 0);
        }
    }

    // A function that calls `object`, or its `methods`, for one linkpy_release.
    void *give_functions(void *address, std::size_t methods, PyObject *object, Origin from)
    {
        Owner *owner = new_owner();
        owner->uses = 1;
        results.emplace(address, owner);
        Handle &handle = handles.try_emplace(address, object, nullptr, from).first->second;
        Py_INCREF(object);
        has_functions(handle, address, methods);
        used = true;
        keep(address, {&owner, 1});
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
        for (void *method : methods_at(address, handle.methods))
            keep(method, owners);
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
            if (it->second.symbol != nullptr || it->second.type != nullptr)
                symbols.erase({it->second.object, it->second.type});
            if (it->second.has_function)
                drop_function(address);
            if (it->second.methods != 0)
                PyMem_Free(address);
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

// The type library beside the file of `object`, if there is one; false if it is no good.
inline bool load_types(PyObject *object, Module &module)
{
    PyRef file(PyObject_GetAttrString(object, "__file__"));
    PyObject *encoded = nullptr;
    if (file.get() == nullptr || file.get() == Py_None || !PyUnicode_FSConverter(file.get(), &encoded))
    {
        PyErr_Clear();
        return true;
    }
    PyRef path(encoded);
    module.file = std::string_view(PyBytes_AS_STRING(path.get()));
    module.file += "-types.so";
    if (access(module.file.c_str(), F_OK) != 0)
        return true;
    module.library = dlopen(module.file.c_str(), RTLD_NOW | RTLD_LOCAL);
    const auto *found = module.library != nullptr
        ? static_cast<const linkpy_types *>(dlsym(module.library, "linkpy_types")) : nullptr;
    if (found != nullptr && found->version == LINKPY_TYPES_VERSION)
    {
        module.names = found->names;
        return true;
    }
    const char *why = module.library == nullptr ? dlerror() : "linkpytypes of this LinkPy did not make it";
    dl_failed(std::string(module.file.c_str()) + ": not a type library: " + why);
    if (module.library != nullptr)
        dlclose(module.library);
    return false;
}

inline bool program_declares(const char *module)
{
    for (const ProgramName *name = program_names(); name->module != nullptr; ++name)
        if (std::strcmp(name->module, module) == 0)
            return true;
    return false;
}

// What the headers say of `name` in `module`; nullptr if nothing.
inline const linkpy_declared *declared_in(const Module &module, const char *name)
{
    if (module.names != nullptr)
    {
        for (const linkpy_declared *declared = module.names; declared->name != nullptr; ++declared)
            if (std::strcmp(declared->name, name) == 0)
                return declared;
        return nullptr;
    }
    for (const ProgramName *of = program_names(); of->module != nullptr; ++of)
        if (module.name == of->module && std::strcmp(of->declared.name, name) == 0)
            return &of->declared;
    return nullptr;
}

inline void *open_module(const char *file, int flags)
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
    const auto it = registry.modules.find(module.get());
    Module opened = it != registry.modules.end() ? it->second : Module{.name = PyText(name)};
    if (opened.library == nullptr && !load_types(module.get(), opened))
        return nullptr;
    if (flags & RTLD_NOW)
    {
        if (opened.names == nullptr && !program_declares(name.c_str()))
            return dl_failed(name + ": no types: "
                             + (opened.file.empty() ? "" : std::string(opened.file.c_str()) + " does not exist, and ")
                             + "the program declares none");
        opened.strict = true;
    }
    if (opened.owner == nullptr)
    {
        opened.owner = Registry::new_owner();
        registry.add(module.get(), {"", name.c_str()}, {&opened.owner, 1}, false);
    }
    ++opened.owner->uses;
    registry.modules.insert_or_assign(module.get(), std::move(opened));
    return module.get();
}

inline int close_module(void *address)
{
    if (address == nullptr)
        return -1;
    Registry &registry = Registry::get();
    if (!Py_IsInitialized())
        return 0;
    GilGuard gil;
    if (const auto it = registry.modules.find(address); it != registry.modules.end())
    {
        if (--it->second.owner->uses == 0)
        {
            const Module module = std::move(it->second);
            registry.modules.erase(it);
            registry.drop(module.owner);
            if (module.library != nullptr)
                dlclose(module.library);
        }
        return 0;
    }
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
    const bool callable = PyCallable_Check(object.get());
    const Type *type = nullptr;
    if (const auto module = registry.modules.find(address); module != registry.modules.end())
    {
        const std::string full = of->name() + "." + name;
        const std::string where = module->second.names != nullptr ? "in " + std::string(module->second.file.c_str()) : "by the program";
        const linkpy_declared *declared = declared_in(module->second, name);
        if (declared != nullptr && (callable || declared->is_struct))
        {
            for (type = types(); type->description != nullptr && std::strcmp(type->description, declared->description) != 0;)
                ++type;
            if (type->description == nullptr)
            {
                const Type *like = types();
                while (like->description != nullptr && std::strcmp(like->type, declared->type) != 0)
                    ++like;
                return dl_failed(full + " is declared " + where + " as " + declared->type + ", "
                                 + (like->description == nullptr
                                        ? (declared->is_struct ? "but no header of this program declares a name of that type or a function that returns it"
                                                               : "which this program has no typedef for")
                                    : "but the program's " + std::string(*like->name != '\0' ? like->name : like->type) + " has another struct, union or enum of that name"));
            }
        }
        else if (callable && module->second.strict)
            return dl_failed(full + " is not declared " + where);
    }
    void *last = of->found[name];
    if (const Handle *before = registry.find(last);
        before != nullptr && before->type == type && same_object(before->object, object.get()))
    {
        registry.keep(last, of->owners);
        return last;
    }
    void *made = nullptr;
    if (type != nullptr && !registry.symbols.contains({object.get(), type}))
    {
        const std::string from = of->name();
        if ((made = type->make(object.get(), {from.c_str(), name})) == nullptr)
            return dl_failed(take_exception(false));
        // That may have run Python code, too.
        of = registry.find(address);
        if (of == nullptr || registry.symbols.contains({object.get(), type}))
        {
            drop_functions(made, type->methods);
            of = registry.find(address);
        }
        if (of == nullptr)
            return dl_failed(std::string(name) + ": the handle was closed");
    }
    last = registry.add(object.get(), {of->name().c_str(), name}, of->owners, callable || type != nullptr, type, made);
    of->found[name] = last;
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
    const Type *cast = types();
    while (cast->description != nullptr && std::strcmp(cast->name, type) != 0)
        ++cast;
    if (cast->description == nullptr)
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
        if (of->second->uses == 1 && registry.find(address)->object == address)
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

template <typename R>
R give_function(PyObject *value, Origin from)
{
    if (value == nullptr)
        return dl_failed(take_exception(true));
    void *address = ClosureMaker<R>::make(value, {from.module, from.function, true}, false);
    if (address == nullptr)
        return dl_failed(take_exception(false));
    return reinterpret_cast<R>(Registry::get().give_functions(address, 0, value, {from.module, from.function, true}));
}

template <typename R>
R give_methods(PyObject *value, Origin from)
{
    using Struct = std::remove_cv_t<std::remove_pointer_t<R>>;
    if (value == nullptr)
        return dl_failed(take_exception(true));
    const std::string whole = std::string(from.module) + "." + from.function + "()";
    void *address = methods_of<Struct>(value, {whole.c_str(), ""});
    if (address == nullptr)
        return dl_failed(take_exception(false));
    return static_cast<R>(Registry::get().give_functions(address, members_of<Struct>().size(), value, {from.module, from.function, true}));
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
extern "C" void *linkpy_module_open(const char *name, int flags) { return linkpy::py::open_module(name, flags); }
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
