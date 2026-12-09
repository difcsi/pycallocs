#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <pycpputils.hpp>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <dlfcn.h>
#include <link.h>
#include "conv_py.hpp"
#include "uqcore.hpp"

// _linkpy_uq: the uniqtype mode's Python host module. linkpy.load hands it a
// uniqtype-mode stub library, and it makes one module in sys.modules per
// foreign module there, each function a callable that converts by the
// function's liballocs type and ffi_calls the stub, whose closure is the
// callee runtime's. No libpython: the host interpreter's API is the one
// there is, as for any extension.
//
// The registry, the host token and the error are the callee runtime's, so
// they are reached through the library's handle. The core linked here is
// for cross_reject only: its own copies of them are never used.

using namespace linkpy::uq;

namespace {

// The callee runtime's C ABI (uqcore.hpp), as the library's handle finds it.
struct Abi
{
    size_t (*functions_copy)(Function **, size_t);
    void (*host_enter)();
    void (*host_leave)();
    int (*take_error)(char *, size_t);
    int (*bind_pending)(char *, size_t);
};

// One per function, for the process's life, as its Function is. Its
// callable is a builtin as the JIT bindings' is, with hostgen's doc; its
// __self__ is the capsule holding this rather than the module, so its
// __qualname__ is PyCapsule.<name>.
struct Callable
{
    PyMethodDef def;
    Function *f;
    const Abi *abi;
    std::string doc;
};

constexpr std::size_t align16(std::size_t n) { return (n + 15) & ~std::size_t{15}; }

// One crossing. Under the GIL, which the callee does not need: the call
// comes on the thread that loaded the library, as in the JIT bindings.
PyObject *call(PyObject *self, PyObject *const *args, Py_ssize_t nargs)
{
    const Callable &c = *static_cast<const Callable *>(PyCapsule_GetPointer(self, nullptr));
    Function &f = *c.f;
    const std::size_t n = f.params.size();
    if (static_cast<std::size_t>(nargs) != n)
        return PyErr_Format(PyExc_TypeError, "%s.%s expects %zu argument(s)", f.module, f.name, n);

    // One block: the return value (libffi writes a whole ffi_arg for a
    // narrower integer), each argument, then their addresses.
    const std::size_t ret_size = align16(std::max<std::size_t>(f.ret->size, sizeof(ffi_arg)));
    std::size_t size = ret_size;
    for (const TypeInfo *t : f.params)
        size += align16(t->size);
    size += n * sizeof(void *);
    alignas(16) unsigned char small[256];
    auto *block = size <= sizeof small ? small : static_cast<unsigned char *>(PyMem_Malloc(size));
    if (!block)
        return PyErr_NoMemory();
    void *ret = block;
    void **argv = reinterpret_cast<void **>(block + size - n * sizeof(void *));
    unsigned char *p = block + ret_size;
    PyObject *result = nullptr;
    for (std::size_t i = 0; i < n; ++i)
    {
        argv[i] = p;
        if (!py::from_py(args[i], *f.params[i], p))
            goto out;
        p += align16(f.params[i]->size);
    }

    // The host token: the handler takes it at entry, so an error there is
    // left for us to raise rather than abort.
    linkpy::py::call_native([&] {
        c.abi->host_enter();
        ffi_call(&f.cif, FFI_FN(f.fn), ret, argv);
        c.abi->host_leave();
    });
    if (char msg[512]; c.abi->take_error(msg, sizeof msg))
        PyErr_Format(PyExc_RuntimeError, "linkpy: ERROR: %s", msg);
    else if (f.ret->kind == Kind::Void)
        result = Py_NewRef(Py_None);
    else
        result = py::to_py(*f.ret, ret);
out:
    if (block != small)
        PyMem_Free(block);
    return result;
}

bool lookup(void *h, Abi &abi, const char *&missing)
{
    std::pair<const char *, void **> syms[] = {
        {"linkpy_uq_functions_copy", reinterpret_cast<void **>(&abi.functions_copy)},
        {"linkpy_uq_host_enter", reinterpret_cast<void **>(&abi.host_enter)},
        {"linkpy_uq_host_leave", reinterpret_cast<void **>(&abi.host_leave)},
        {"linkpy_uq_take_error", reinterpret_cast<void **>(&abi.take_error)},
        {"linkpy_uq_bind_pending", reinterpret_cast<void **>(&abi.bind_pending)},
    };
    for (auto &[name, out] : syms)
        if (!(*out = dlsym(h, name)))
        {
            missing = name;
            return false;
        }
    return true;
}

// The library's own functions: the registry has every bound library's.
std::vector<Function *> functions_of(void *h, const Abi &abi)
{
    link_map *lm = nullptr;
    std::vector<Function *> fs;
    if (dlinfo(h, RTLD_DI_LINKMAP, &lm) != 0)
        return fs;
    // A snapshot: another thread's dlopen may grow the registry meanwhile.
    std::vector<Function *> all;
    for (std::size_t n; (n = abi.functions_copy(all.data(), all.size())) > all.size();)
        all.resize(n);
    for (Function *f : all)
    {
        Dl_info info;
        link_map *in = nullptr;
        if (dladdr1(f->fn, &info, reinterpret_cast<void **>(&in), RTLD_DL_LINKMAP) && in == lm)
            fs.push_back(f);
    }
    return fs;
}

bool cross_byref()
{
    const char *env = std::getenv("LINKPY_CROSS_BYREF");
    return env && *env && std::strcmp(env, "0") != 0;
}

PyObject *import_error(const std::string &text)
{
    PyErr_SetString(PyExc_ImportError, text.c_str());
    return nullptr;
}

// Each module, made and put into sys.modules, or none.
PyObject *add_modules(const std::vector<std::pair<std::string, std::vector<Function *>>> &mods,
                      const Abi *abi)
{
    PyObject *sys_modules = PyImport_GetModuleDict(); // borrowed
    for (const auto &[name, fs] : mods)
        if (int has = PyDict_ContainsString(sys_modules, name.c_str()); has != 0)
            return has < 0 ? nullptr
                           : import_error("linkpy: ERROR: sys.modules already has '" + name
                                          + "'; refusing to overwrite");
    PyObject *names = PyList_New(0);
    if (!names)
        return nullptr;
    for (const auto &[name, fs] : mods)
    {
        PyObject *modname = PyUnicode_FromString(name.c_str());
        PyObject *mod = modname ? PyModule_NewObject(modname) : nullptr;
        bool ok = mod && PyList_Append(names, modname) == 0;
        for (std::size_t i = 0; ok && i < fs.size(); ++i)
        {
            Callable *c = nullptr;
            try
            {
                c = new Callable{
                    {fs[i]->name, reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(call)),
                     METH_FASTCALL, nullptr},
                    fs[i], abi, std::string("linkpy cross-language: ") + name + "." + fs[i]->name};
                c->def.ml_doc = c->doc.c_str();
            }
            catch (const std::bad_alloc &)
            {
                PyErr_NoMemory();
            }
            PyObject *cap = c ? PyCapsule_New(c, nullptr, nullptr) : nullptr;
            PyObject *fn = cap ? PyCFunction_NewEx(&c->def, cap, modname) : nullptr;
            ok = fn && PyModule_Add(mod, fs[i]->name, fn) == 0;
            Py_XDECREF(cap);
        }
        ok = ok && PyDict_SetItem(sys_modules, modname, mod) == 0;
        Py_XDECREF(mod);
        Py_XDECREF(modname);
        if (!ok)
        {
            // The ones made so far go again: the load failed.
            PyObject *exc = PyErr_GetRaisedException();
            for (Py_ssize_t j = 0; j < PyList_GET_SIZE(names); ++j)
                if (PyDict_DelItem(sys_modules, PyList_GET_ITEM(names, j)) < 0)
                    PyErr_Clear();
            PyErr_SetRaisedException(exc);
            Py_DECREF(names);
            return nullptr;
        }
    }
    return names;
}

// register(path): binds the uniqtype-mode stub library at path, makes its
// modules, and returns their names; None if it is not one, for linkpy.py to
// load as a linkstub. ImportError when the library or any of its functions
// is refused, with every line already "linkpy: ...".
PyObject *register_lib(PyObject *, PyObject *arg)
{
    const char *path = PyUnicode_AsUTF8(arg);
    if (!path)
        return nullptr;
    // RTLD_LOCAL until it is accepted: a refused library's runtime, a
    // Python one's interpreter above all, must not export its symbols over
    // ours. Never closed: the closures and their Functions are the process's.
    void *h = dlopen(path, RTLD_NOW);
    if (!h)
        return import_error(std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror());
    if (!dlsym(h, "linkpy_uniqtype_mode"))
        Py_RETURN_NONE;
    // Before the bind, which in a Python callee's runtime could already
    // start its own CPython beside ours: as the auditor refuses a
    // same-language linkstub.
    auto *lang = reinterpret_cast<const char *(*)()>(dlsym(h, "linkpy_uq_callee_lang"));
    if (!lang)
        return import_error(std::string("linkpy: ERROR: ") + path
                            + " has no linkpy_uq_callee_lang; not a uniqtype-mode stub library");
    if (std::strcmp(lang(), "python") == 0)
    {
        // Nor may a call from C into it start that CPython.
        if (auto *refuse = reinterpret_cast<void (*)(void *, const char *)>(dlsym(h, "linkpy_uq_refuse")))
            refuse(h, "the Python host refused its stub library: the host language matches the callee "
                      "language (python)");
        return import_error(std::string("linkpy: ERROR: ") + path
                            + ": the host language matches the callee language (python); a same-language "
                              "stub library would alias two interpreters in one process");
    }
    // Global, as linkpy.py loads a linkstub: the extensions the callee VM
    // loads bind to its symbols (luaproxy to lua_*).
    if (!dlopen(path, RTLD_NOW | RTLD_GLOBAL))
        return import_error(std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror());
    try
    {
        auto abi = std::make_unique<Abi>();
        const char *missing = nullptr;
        if (!lookup(h, *abi, missing))
            return import_error(std::string("linkpy: ERROR: ") + path + " has no " + missing
                                + "; not a uniqtype-mode stub library");
        // A dlopen()ed library's constructor left its bind for later:
        // liballocs hears of the library only once dlopen returns. The text
        // is finished, its every line "linkpy: ...".
        std::vector<char> text(1 << 16);
        if (abi->bind_pending(text.data(), text.size()))
            return import_error(text.data());

        std::vector<std::pair<std::string, std::vector<Function *>>> mods;
        std::string refused;
        const bool byref = cross_byref();
        for (Function *f : functions_of(h, *abi))
        {
            // As the auditor: every function refused, so all are seen at once.
            if (std::string e = cross_reject(*f, byref); !e.empty())
                refused += (refused.empty() ? "" : "\n") + ("linkpy: ERROR: " + e);
            // First seen first, as hostgen.
            auto m = std::find_if(mods.begin(), mods.end(),
                                  [&](const auto &e) { return e.first == f->module; });
            if (m == mods.end())
                mods.push_back({f->module, {f}});
            else
                m->second.push_back(f);
        }
        if (!refused.empty())
            return import_error(refused);
        // For the process's life from here, as the callables that use it.
        return add_modules(mods, abi.release());
    }
    catch (const std::bad_alloc &)
    {
        return PyErr_NoMemory();
    }
}

PyMethodDef methods[] = {
    {"register", register_lib, METH_O,
     "register(path) -> list[str] | None: the modules of the uniqtype-mode stub library at path, "
     "put into sys.modules; None if the library is not one."},
    {nullptr, nullptr, 0, nullptr}};

PyModuleDef moddef = {PyModuleDef_HEAD_INIT, "_linkpy_uq",
                      "LinkPy's uniqtype mode, Python host side.", -1, methods,
                      nullptr, nullptr, nullptr, nullptr};

} // namespace

PyMODINIT_FUNC PyInit__linkpy_uq()
{
    // The TypeInfos are the callee runtime's, whose lang is its own.
    py::state = &TypeInfo::host;
    return PyModule_Create(&moddef);
}
