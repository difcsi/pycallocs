#include <Python.h>
#include <pycpputils.hpp>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <vector>
#include <pthread.h>
#include "conv_py.hpp"
#include "uqcore.hpp"
#include "uqstub.h"

// The uniqtype mode's Python callee runtime: a stub library built by pystubgen
// --uniqtype links it, and its constructor hands linkpy_uq_bind the stub
// functions. Each gets a libffi closure calling handler(), which converts by
// the function's liballocs type, as a JIT trampoline does by its C++ types.

using namespace linkpy::uq;

namespace {

// The interpreter starts at the first call, not at load, and the GIL is then
// parked, as in cpython/template.cpp: a host may set PYTHONPATH between
// loading the library and calling it, and Python threads must run while the
// C host does.
PyThreadState *main_thread_state = nullptr;
std::once_flag vm_once;
bool vm_started = false;
pthread_t vm_thread;

// The bound stub libraries' directories, searched after src. A library
// bound once the VM is up (dlopen) adds its own at the next call rather than
// in linkpy_uq_bind: that runs under the loader's lock, where taking the GIL
// could wait on a thread that waits for the lock.
std::mutex dirs_mutex;
std::vector<std::string> dirs_pending;
std::set<std::string> dirs_seen;
std::atomic<bool> have_dirs_pending{false};

// Under the GIL.
void add_pending_dirs()
{
    std::vector<std::string> dirs;
    {
        std::lock_guard lock(dirs_mutex);
        dirs.swap(dirs_pending);
        have_dirs_pending.store(false, std::memory_order_relaxed);
    }
    PyObject *path = PySys_GetObject("path");
    for (const std::string &d : dirs)
    {
        PyObject *s = PyUnicode_FromString(d.c_str());
        if (!s || !path || PyList_Append(path, s) < 0)
        {
            std::fprintf(stderr, "linkpy: WARNING: cannot add %s to sys.path; modules beside its "
                         "stub library are not found\n", d.c_str());
            PyErr_Print();
        }
        Py_XDECREF(s);
    }
}

void start_vm()
{
    linkpy::py::init_py();
    add_pending_dirs();
    main_thread_state = PyEval_SaveThread();
    vm_thread = pthread_self();
    vm_started = true;
}

__attribute__((destructor)) void stop_vm()
{
    // Py_Finalize belongs to the thread that started the interpreter.
    if (!vm_started || !pthread_equal(pthread_self(), vm_thread))
        return;
    PyEval_RestoreThread(main_thread_state);
    Py_Finalize();
}

linkpy::py::CallSite &site_of(const Function &f) { return *static_cast<linkpy::py::CallSite *>(f.lang); }

// libffi reads an integral result narrower than ffi_arg as a whole ffi_arg,
// widened by the type's signedness.
bool ret_from_py(PyObject *r, const Function &f, void *ret)
{
    const TypeInfo &t = *f.ret;
    const bool integral = t.kind == Kind::SInt || t.kind == Kind::UInt || t.kind == Kind::Bool;
    if (!integral || t.size >= sizeof(ffi_arg))
        return py::from_py(r, t, ret);
    unsigned char buf[sizeof(ffi_arg)] = {};
    if (!py::from_py(r, t, buf))
        return false;
    ffi_arg v;
    std::memcpy(&v, buf, sizeof v);
    if (t.kind == Kind::SInt)
    {
        const unsigned shift = 8 * (sizeof v - t.size);
        v = static_cast<ffi_arg>(static_cast<ffi_sarg>(v << shift) >> shift);
    }
    std::memcpy(ret, &v, sizeof v);
    return true;
}

// The call under the GIL: nullptr, or what failed, with the Python error
// printed already (resolve_callable prints its own) or still set.
const char *call(Function &f, void *ret, void **args, unsigned &bad_arg)
{
    PyObject *module = nullptr, *fn;
    try
    {
        fn = linkpy::py::resolve_callable(site_of(f), &module);
    }
    catch (const std::exception &)
    {
        return "cannot find the function";
    }
    Py_DECREF(module);

    const std::size_t n = f.params.size();
    // One slot before the arguments, for PY_VECTORCALL_ARGUMENTS_OFFSET.
    PyObject *small[9];
    std::unique_ptr<PyObject *[]> big;
    PyObject **argv = small;
    if (n + 1 > std::size(small))
    {
        big.reset(new (std::nothrow) PyObject *[n + 1]);
        if (!big)
        {
            Py_DECREF(fn);
            PyErr_NoMemory();
            return "cannot pass the arguments";
        }
        argv = big.get();
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        argv[i + 1] = py::to_py(*f.params[i], args[i]);
        if (!argv[i + 1])
        {
            bad_arg = static_cast<unsigned>(i + 1);
            while (i--)
                Py_DECREF(argv[i + 1]);
            Py_DECREF(fn);
            return "cannot pass argument";
        }
    }
    PyObject *r = PyObject_Vectorcall(fn, argv + 1, n | PY_VECTORCALL_ARGUMENTS_OFFSET, nullptr);
    for (std::size_t i = 0; i < n; ++i)
        Py_DECREF(argv[i + 1]);
    Py_DECREF(fn);
    if (!r)
        return "the call failed";
    const bool ok = f.ret->kind == Kind::Void || ret_from_py(r, f, ret);
    Py_DECREF(r);
    return ok ? nullptr : "cannot convert the return value";
}

// Every closure's. Nothing may unwind into libffi's frames.
void handler(ffi_cif *, void *ret, void **args, void *user)
{
    // The host's token is for this entry only: take it before anything can
    // call another stub.
    const bool from_host = linkpy_uq_in_host_call();
    Function &f = *static_cast<Function *>(user);
    const char *what = "cannot start Python";
    unsigned bad_arg = 0;
    try
    {
        linkpy::py::ensure_vm();
        what = "cannot call Python";
        linkpy::py::GilGuard gil;
        if (have_dirs_pending.load(std::memory_order_relaxed))
            add_pending_dirs();
        what = call(f, ret, args, bad_arg);
        if (what && PyErr_Occurred())
            PyErr_Print();
    }
    catch (...)
    {
    }
    if (!what)
        return;

    char text[64];
    if (bad_arg)
    {
        std::snprintf(text, sizeof text, "%s %u", what, bad_arg);
        what = text;
    }
    if (!from_host)
    {
        try
        {
            fail(f, what);
        }
        catch (...)
        {
            std::abort();
        }
    }
    // The host raises it once the call returns; the result is not used.
    char msg[512];
    std::snprintf(msg, sizeof msg, "%s.%s: %s", f.module, f.name, what);
    linkpy_uq_set_error(msg);
    if (f.ret->kind != Kind::Void)
        std::memset(ret, 0, f.ret->size > sizeof(ffi_arg) ? f.ret->size : sizeof(ffi_arg));
}

[[noreturn]] void bind_failed(const char *module, const char *name, const char *what)
{
    std::fprintf(stderr, "linkpy: ERROR: %s.%s: %s\n", module, name, what);
    std::exit(1);
}

// f's stub library's directory onto sys.path, at the next call.
void add_lib_dir(const Function &f)
{
    std::string dir = init_lib_dir(f);
    if (dir.empty())
    {
        std::fprintf(stderr, "linkpy: WARNING: %s.%s: cannot find its stub library's directory, so "
                     "modules beside the library are not found (dladdr or realpath failed)\n",
                     f.module, f.name);
        return;
    }
    std::lock_guard lock(dirs_mutex);
    if (dirs_seen.insert(dir).second)
    {
        dirs_pending.push_back(std::move(dir));
        have_dirs_pending.store(true, std::memory_order_relaxed);
    }
}

// A deferred library's bind (linkpy_uq_bind_pending's or its first call's):
// as linkpy_uq_bind's, but what failed is handed back, as the load can no
// longer be refused. Its directory is found here too: under dlopen,
// librunt's dladdr aborts when it is the process's first.
std::string bind_lazily(Function *fs, std::size_t n, std::size_t &bad)
{
    for (bad = 0; bad < n; ++bad)
        if (std::string e = resolve(fs[bad]); !e.empty())
            return e;
    for (bad = 0; bad < n; ++bad)
        if (!install_closure(fs[bad], handler))
            return "cannot make its libffi closure";
    add_lib_dir(fs[0]);
    return "";
}

} // namespace

// The one interpreter of the process, whichever stub library calls first.
void linkpy::py::ensure_vm()
{
    std::call_once(vm_once, start_vm);
}

// From each stub library's constructor. A function liballocs cannot type,
// or LinkPy cannot marshal, refuses the load, as the auditor does.
extern "C" LINKPY_UQ_API void linkpy_uq_bind(const struct linkpy_uq_fn *fns, int n)
{
    const char *module = n > 0 ? fns[0].module : "?", *name = n > 0 ? fns[0].name : "?";
    try
    {
        // For the process's life: the closures point at them.
        auto *funcs = new Function[n];
        auto *sites = new linkpy::py::CallSite[n];
        for (int i = 0; i < n; ++i)
        {
            Function &f = funcs[i];
            f.name = fns[i].name;
            f.module = fns[i].module;
            f.fn = fns[i].fn;
            f.slot = fns[i].slot;
            sites[i] = {f.module, f.name, nullptr, nullptr};
            f.lang = &sites[i];
        }
        bool later = false;
        for (int i = 0; i < n && !later; ++i)
        {
            module = funcs[i].module;
            name = funcs[i].name;
            std::string e = resolve(funcs[i]);
            // Untyped under a live liballocs: dlopen() is loading this
            // library and liballocs hears of it when that returns.
            later = !funcs[i].type && liballocs_live();
            if (!e.empty() && !later)
                bind_failed(module, name, e.c_str());
        }
        // Not yet: the link-time check of the Python functions, which the
        // auditor runs at this point.
        if (later)
        {
            if (!defer(funcs, n, bind_lazily))
                bind_failed(module, name, "out of memory");
        }
        else
        {
            for (int i = 0; i < n; ++i)
                if (!install_closure(funcs[i], handler))
                    bind_failed(funcs[i].module, funcs[i].name, "cannot make its libffi closure");
            if (n > 0)
                add_lib_dir(funcs[0]);
        }
    }
    catch (const std::bad_alloc &)
    {
        bind_failed(module, name, "out of memory");
    }
    catch (...)
    {
        bind_failed(module, name, "unexpected C++ exception while binding");
    }
}
