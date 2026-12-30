#include <pycpputils.hpp>
#include <pycallback.hpp>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace linkpy::py {

PythonStart python_start;

// Python with a home, isolated from the environment, as a server that names one expects.
static bool init_with_home(const std::string &home)
{
    PyPreConfig preconfig;
    PyPreConfig_InitIsolatedConfig(&preconfig);
    preconfig.utf8_mode = -1; // by the locale
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    std::error_code ec;
    const bool venv = std::filesystem::exists(home + "/pyvenv.cfg", ec);
    PyStatus status = Py_PreInitialize(&preconfig);
    if (!PyStatus_Exception(status))
        status = PyConfig_SetBytesString(&config, venv ? &config.program_name : &config.home,
                                         (venv ? home + "/bin/python" : home).c_str());
    if (!PyStatus_Exception(status))
        status = Py_InitializeFromConfig(&config);
    PyConfig_Clear(&config);
    if (PyStatus_Exception(status))
        python_start.error = status.err_msg != nullptr ? status.err_msg : "it exited";
    return !PyStatus_Exception(status);
}

bool init_py()
{
    python_start.tried = true;
    // 0: do not install Python's signal handlers; the host is a C program
    // and SIGINT (or its own handler for it) is the host's business.
    if (python_start.home.empty())
        Py_InitializeEx(0);
    else if (!init_with_home(python_start.home))
        return false;
    // `src` next to the working directory is searched for modules (the
    // convention of LinkPy's own tests), as an absolute path and only when it
    // exists: a server's working directory is wherever its application lives.
    std::error_code ec;
    if (std::filesystem::is_directory("src", ec))
    {
        const std::string src = std::filesystem::absolute("src", ec).string();
        PyObject *sysPath = PySys_GetObject("path");
        PyList_Append(sysPath, PyUnicode_FromString(src.c_str()));
    }
    return true;
}

PyObject *import_module(const char *name)
{
    PyObject *pName, *pModule;
    pName = PyUnicode_FromString(name);
    pModule = PyImport_Import(pName);
    Py_DECREF(pName);
    return pModule;
}
PyObject *import_function(PyObject *module, const char *name)
{
    PyObject *pFunc;
    pFunc = PyObject_GetAttrString(module, name);
    if (pFunc && PyCallable_Check(pFunc))
    {
        return pFunc;
    }
    else
    {
        PyErr_Print();
        return NULL;
    }
}
void print_exception() noexcept
{
#if PY_VERSION_HEX >= 0x030C0000
    if (PyObject *exc = PyErr_GetRaisedException())
    {
        PyErr_DisplayException(exc);
        Py_DECREF(exc);
    }
#else
    PyObject *type, *value, *tb;
    PyErr_Fetch(&type, &value, &tb);
    PyErr_NormalizeException(&type, &value, &tb);
    if (type)
        PyErr_Display(type, value, tb);
    Py_XDECREF(type);
    Py_XDECREF(value);
    Py_XDECREF(tb);
#endif
    PyErr_Clear();
}

std::string take_exception(bool print)
{
    std::string text = "a Python error";
#if PY_VERSION_HEX >= 0x030C0000
    PyRef exc(PyErr_GetRaisedException());
#else
    PyObject *type, *value, *tb;
    PyErr_Fetch(&type, &value, &tb);
    PyErr_NormalizeException(&type, &value, &tb);
    PyRef exc(value), type_ref(type), tb_ref(tb);
#endif
    if (exc.get() == nullptr)
        return text;
    text = Py_TYPE(exc.get())->tp_name;
    PyRef str(PyObject_Str(exc.get()));
    if (const char *s = str.get() == nullptr ? nullptr : PyUnicode_AsUTF8(str.get()); s != nullptr && *s != '\0')
        text = text + ": " + s;
    PyErr_Clear();
    if (print)
    {
#if PY_VERSION_HEX >= 0x030C0000
        PyErr_SetRaisedException(Py_NewRef(exc.get()));
#else
        PyErr_Restore(Py_XNewRef(type), Py_XNewRef(value), Py_XNewRef(tb));
#endif
        print_exception();
    }
    return text;
}

void python_failed()
{
    throw Unconvertible(take_exception(false));
}

void close_object(PyObject *object) noexcept
{
    PyRef close(PyObject_GetAttrString(object, "close"));
    if (close.get() == nullptr && PyErr_ExceptionMatches(PyExc_AttributeError))
        PyErr_Clear();
    else if (PyRef done(close.get() == nullptr ? nullptr : PyObject_CallNoArgs(close.get())); done.get() == nullptr)
        print_exception();
}

static thread_local RaiseScope *raise_scope = nullptr;

RaiseScope::RaiseScope(bool returns_object) noexcept : outer(raise_scope), returns_object(returns_object) { raise_scope = this; }

RaiseScope::~RaiseScope()
{
    raise_scope = outer;
    std::free(message);
    for (PyObject *object : released)
        Py_DECREF(object);
}

void RaiseScope::keep(PyObject *object)
{
    if (raise_scope != nullptr && raise_scope->returns_object)
        raise_scope->released.push_back(Py_NewRef(object));
}

bool RaiseScope::set(const char *message) noexcept
{
    if (raise_scope == nullptr)
        return false;
    std::free(raise_scope->message);
    raise_scope->message = strdup(c_address(message));
    return true;
}

bool RaiseScope::raised() const noexcept
{
    if (message == nullptr)
        return false;
    if (PyRef text(PyUnicode_DecodeUTF8(message, std::strlen(message), "replace")); text.get() != nullptr)
        PyErr_SetObject(PyExc_RuntimeError, text.get());
    return true;
}

PyObject *resolve_callable(CallSite &site, PyObject **module_out)
{
    PyObject *function = find_callable(site, module_out);
    if (function == nullptr)
    {
        PyErr_Print();
        throw std::runtime_error(std::string("Failed to import function ") + site.module + "." + site.function);
    }
    return function;
}

PyObject *find_callable(CallSite &site, PyObject **module_out)
{
    if (site.module_name == nullptr)
    {
        site.module_name = PyUnicode_InternFromString(site.module);
        site.function_name = PyUnicode_InternFromString(site.function);
        if (site.module_name == nullptr || site.function_name == nullptr)
            return nullptr;
    }
    // The live sys.modules entry: a dictionary lookup, no import machinery.
    // NULL without an error means "not imported": the first call, or the host
    // dropped it, so import it the way import_module did. (A module that
    // another thread is still initialising would be returned as is; calls
    // come from the thread that loaded the library, under the GIL.)
    PyObject *module = PyImport_GetModule(site.module_name);
    if (module == nullptr)
    {
        if (PyErr_Occurred())
            return nullptr;
        module = PyImport_Import(site.module_name);
        if (module == nullptr)
            return nullptr;
    }
    PyObject *function = PyObject_GetAttr(module, site.function_name);
    if (function == nullptr || !PyCallable_Check(function))
    {
        if (function != nullptr)
            PyErr_Format(PyExc_TypeError, "%U.%U is not callable", site.module_name, site.function_name);
        Py_XDECREF(function);
        Py_DECREF(module);
        return nullptr;
    }
    *module_out = module;
    return function;
}

PyObject *call_function(PyObject *pFunc, PyObject *args)
{
    PyObject *pValue;
    pValue = PyObject_CallObject(pFunc, args);
    if (pValue != NULL)
    {
        return pValue;
    }
    else
    {
        PyErr_Print();
        return NULL;
    }
}

// Argument marshalling is handled generically by arg_to_PyObject /
// T_to_PyObject (pycpputils.hpp) via the run_function templates — no hardcoded
// per-type argument packing here.

// PyObject_to_T is a template defined in pycpputils.hpp so that every use site
// (including the runtime-generated linkstub.cpp) can instantiate it.

// Bridge for by-reference (pointer) arguments: wrap a raw C address in a
// pycallocs proxy by calling the `allocs` module's proxy_from_address(int).
// Going through the Python C-API (already linked into the stub) avoids the
// RTLD_LOCAL symbol-visibility problem of calling Proxy_GetOrCreateBase directly.
PyObject *proxy_from_c_ptr(const void *ptr)
{
    // Cache allocs.proxy_from_address for the process lifetime. The lazy init
    // runs under the GIL, which every marshalling caller holds.
    static PyObject *bridge = nullptr;
    if (bridge == nullptr)
    {
        PyObject *mod = PyImport_ImportModule("allocs");
        if (mod == nullptr) return nullptr;
        bridge = PyObject_GetAttrString(mod, "proxy_from_address");
        Py_DECREF(mod);
        if (bridge == nullptr) return nullptr;
    }

    PyObject *addr = PyLong_FromVoidPtr(const_cast<void *>(ptr));
    if (addr == nullptr) return nullptr;
    PyObject *proxy = PyObject_CallOneArg(bridge, addr); // new ref or NULL+exc
    Py_DECREF(addr);
    return proxy;
}

// Inverse bridge for by-reference arguments arriving FROM a Python host: the
// proxy's underlying address, via allocs.address_of. Older allocs builds
// predate address_of, so fall back to debug_handle_info (whose first tuple
// element is the same pointer) -- that keeps a prebuilt extension usable.
void *ptr_from_proxy(PyObject *obj)
{
    static PyObject *bridge = nullptr;
    static bool bridge_is_debug = false;
    if (bridge == nullptr)
    {
        PyObject *mod = PyImport_ImportModule("allocs");
        if (mod == nullptr)
        {
            PyErr_Print();
            throw std::runtime_error("ptr_from_proxy: cannot import allocs "
                                     "(is the pycallocs extension on PYTHONPATH?)");
        }
        bridge = PyObject_GetAttrString(mod, "address_of");
        if (bridge == nullptr)
        {
            PyErr_Clear();
            bridge = PyObject_GetAttrString(mod, "debug_handle_info");
            bridge_is_debug = true;
        }
        Py_DECREF(mod);
        if (bridge == nullptr)
        {
            PyErr_Print();
            throw std::runtime_error("ptr_from_proxy: allocs has neither "
                                     "address_of nor debug_handle_info");
        }
    }

    PyObject *res = PyObject_CallOneArg(bridge, obj);
    if (res == nullptr)
    {
        PyErr_Print();
        throw std::runtime_error("ptr_from_proxy: not a pycallocs proxy "
                                 "(by-reference arguments must be proxies over "
                                 "liballocs-typed C memory)");
    }
    PyObject *addr_obj = bridge_is_debug ? PyTuple_GetItem(res, 0) /* borrowed */
                                         : res;
    void *addr = addr_obj ? PyLong_AsVoidPtr(addr_obj) : nullptr;
    bool failed = (PyErr_Occurred() != nullptr);
    Py_DECREF(res);
    if (failed)
    {
        PyErr_Print();
        throw std::runtime_error("ptr_from_proxy: cannot read proxy address");
    }
    return addr;
}

} // namespace linkpy::py

extern "C" void linkpy_raise(const char *message)
{
    if (!linkpy::py::RaiseScope::set(message))
        std::fprintf(stderr, "linkpy: ERROR: linkpy_raise: not in a function called from Python\n");
}
