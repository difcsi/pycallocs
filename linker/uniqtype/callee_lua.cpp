#include <luacpputils.hpp>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <vector>
#include "conv_lua.hpp"
#include "linkgen.hpp"
#include "linkstub_cache.hpp"
#include "luacheck.hpp"
#include "uqcore.hpp"
#include "uqstub.h"

// The uniqtype mode's Lua callee runtime: a stub library built by pystubgen
// --uniqtype links it, and its constructor hands linkpy_uq_bind the stub
// functions. Each gets a libffi closure calling handler(), which converts by
// the function's liballocs type, as a JIT trampoline does by its C++ types.
// The state is luacpputils' one, as the linkstub's: no lock, so calls from
// two threads at once race, as they do there.

using namespace linkpy::uq;

namespace {

// The state starts at the first call, not at load, as in
// lua/template_lua.cpp: a host may set LUA_PATH between loading the library
// and calling it.
std::once_flag vm_once;

// The bound stub libraries' directories, searched after everything else. A
// library adds its own at the next call rather than in linkpy_uq_bind, which
// may run before the state exists, or on another thread during a call.
std::mutex dirs_mutex;
std::vector<std::string> dirs_pending;
std::set<std::string> dirs_seen;
std::atomic<bool> have_dirs_pending{false};

void set_text(std::string &s, const char *text) noexcept
{
    try
    {
        s = text;
    }
    catch (...)
    {
    }
}

// lua.c's message handler: the error object as a string, and a traceback.
int traceback(lua_State *L)
{
    const char *msg = lua_tostring(L, 1);
    if (!msg)
    {
        if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING)
            return 1;
        msg = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
    }
    luaL_traceback(L, L, msg, 1);
    return 1;
}

// The error object a lua_pcall left on top, on stderr.
void print_error(lua_State *L)
{
    const char *msg = lua_tostring(L, -1);
    std::fprintf(stderr, "%s\n", msg ? msg : "(error object is not a string)");
}

// Under lua_pcall: add_module_dir's pushes can raise.
int add_dirs(lua_State *L)
{
    for (const std::string &d : *static_cast<std::vector<std::string> *>(lua_touserdata(L, 1)))
        linkpy::lua::add_module_dir(L, d.c_str());
    return 0;
}

void add_pending_dirs(lua_State *L)
{
    std::vector<std::string> dirs;
    {
        std::lock_guard lock(dirs_mutex);
        dirs.swap(dirs_pending);
        have_dirs_pending.store(false, std::memory_order_relaxed);
    }
    if (!lua_checkstack(L, 2))
        return;
    lua_pushcfunction(L, add_dirs);
    lua_pushlightuserdata(L, &dirs);
    if (lua_pcall(L, 1, 0, 0) != LUA_OK)
    {
        for (const std::string &d : dirs)
            std::fprintf(stderr, "linkpy: WARNING: cannot add %s to package.path; modules beside its "
                         "stub library are not found\n", d.c_str());
        print_error(L);
        lua_pop(L, 1);
    }
}

// One call, from the handler's frame: what call() fills in.
struct Call
{
    Function *f;
    void *ret;
    void **args;
    const char *what; // nullptr: done
    unsigned bad_arg;
    std::string err;  // what a conversion or the lookup said
};

// libffi reads an integral result narrower than ffi_arg as a whole ffi_arg,
// widened by the type's signedness.
bool ret_from_lua(lua_State *L, const Function &f, void *ret, std::string &err)
{
    const TypeInfo &t = *f.ret;
    const bool integral = t.kind == Kind::SInt || t.kind == Kind::UInt || t.kind == Kind::Bool;
    if (!integral || t.size >= sizeof(ffi_arg))
        return lua::from_lua(L, -1, t, ret, err);
    unsigned char buf[sizeof(ffi_arg)] = {};
    if (!lua::from_lua(L, -1, t, buf, err))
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

// The call, under the handler's lua_pcall: a Lua error anywhere in it (the
// function's, a metamethod's, out of memory) ends it there with c.what
// saying which step. It holds no C++ object of its own across a Lua call.
int call(lua_State *L)
{
    Call &c = *static_cast<Call *>(lua_touserdata(L, 1));
    Function &f = *c.f;
    c.what = "cannot find the function";
    try
    {
        linkpy::lua::push_module_function(L, f.module, f.name);
    }
    // Not catch (...): a Lua built as C++ throws its errors through here,
    // and its lua_pcall must catch them.
    catch (const std::exception &e)
    {
        set_text(c.err, e.what());
        return 0;
    }
    const std::size_t n = f.params.size();
    c.what = "cannot pass the arguments";
    if (!lua_checkstack(L, static_cast<int>(n) + LUA_MINSTACK))
    {
        set_text(c.err, "Lua stack overflow");
        return 0;
    }
    c.what = "cannot pass argument";
    // Set first: a Lua error in to_lua (out of memory) leaves it naming i.
    for (std::size_t i = 0; i < n; ++i)
    {
        c.bad_arg = static_cast<unsigned>(i + 1);
        if (!lua::to_lua(L, *f.params[i], c.args[i], c.err))
            return 0;
    }
    c.bad_arg = 0;
    c.what = "the call failed";
    const bool is_void = f.ret->kind == Kind::Void;
    lua_call(L, static_cast<int>(n), is_void ? 0 : 1);
    c.what = "cannot convert the return value";
    if (!is_void && !ret_from_lua(L, f, c.ret, c.err))
        return 0;
    c.what = nullptr;
    return 0;
}

// Every closure's. Nothing may unwind into libffi's frames, nor a Lua error
// longjmp over them.
void handler(ffi_cif *, void *ret, void **args, void *user)
{
    // The host's token is for this entry only: take it before anything can
    // call another stub.
    const bool from_host = linkpy_uq_in_host_call();
    Function &f = *static_cast<Function *>(user);
    // Its host refused its library (linkpy_uq_refuse): not this VM's call.
    if (const char *why = __atomic_load_n(&f.refused, __ATOMIC_ACQUIRE))
    {
        try
        {
            fail(f, why);
        }
        catch (...)
        {
            std::abort();
        }
    }
    Call c{&f, ret, args, "cannot start Lua", 0, {}};
    try
    {
        linkpy::lua::ensure_vm();
        lua_State *L = linkpy::lua::lua_state();
        const int base = lua_gettop(L);
        c.what = "cannot call Lua";
        if (have_dirs_pending.load(std::memory_order_relaxed))
            add_pending_dirs(L);
        if (lua_checkstack(L, 3))
        {
            lua_pushcfunction(L, traceback);
            lua_pushcfunction(L, call);
            lua_pushlightuserdata(L, &c);
            if (lua_pcall(L, 1, 0, base + 1) != LUA_OK)
                print_error(L);
        }
        lua_settop(L, base);
    }
    catch (const std::exception &e)
    {
        set_text(c.err, e.what());
    }
    catch (...)
    {
        set_text(c.err, "unexpected C++ exception");
    }
    if (!c.what)
        return;
    if (!c.err.empty())
        std::fprintf(stderr, "%s\n", c.err.c_str());

    const char *what = c.what;
    char text[64];
    if (c.bad_arg)
    {
        std::snprintf(text, sizeof text, "%s %u", what, c.bad_arg);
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

// f's stub library's directory onto package.path and cpath, at the next call.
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

// The link-time check of fs' Lua functions, unless LINKPY_CHECK=0, as the
// auditor runs it (in a state of its own, searching the library's directory
// last): "" or check_failure's report, whose closing line says what is
// refused: "load", or "call into" (a deferred library's first call). A
// host that makes its modules reachable only after loading the library
// turns it off.
std::string check_library(const Function *fs, std::size_t n, const char *refused)
{
    const char *env = linkpy_getenv("LINKPY_CHECK");
    if (n == 0 || (env && std::strcmp(env, "0") == 0))
        return "";
    std::vector<FunLinkEntry> entries;
    for (std::size_t i = 0; i < n; ++i)
        entries.emplace_back(fs[i].module, fs[i].name, "", std::vector<std::pair<std::string, std::string>>{});
    const linkpy::check::CheckReport report = linkpy::lua::check_functions(entries, init_lib_dir(fs[0]));
    std::string lib = lib_name(fs[0]);
    return linkpy::gen::check_failure(report, entries, linkpy::gen::Callee::Lua,
                                      "LINKPY_CHECK=0 skips the check",
                                      std::string("refusing to ") + refused + " "
                                          + (lib.empty() ? "its stub library" : lib));
}

// A dlopen()ed library's bind (bind_now's in its constructor, or a deferred
// one's at linkpy_uq_bind_pending or its first call): as linkpy_uq_bind's,
// but what failed is handed back, as the constructor may not exit inside a
// dlopen; a failed check as its report (bad = n), "refusing to <refusing>". Its directory
// is found here too: under dlopen, librunt's dladdr aborts when it is the
// process's first.
std::string bind_lazily(Function *fs, std::size_t n, std::size_t &bad, const char *refusing)
{
    for (bad = 0; bad < n; ++bad)
        if (std::string e = resolve(fs[bad]); !e.empty() || !(e = check_stub(fs[bad])).empty())
            return e;
    if (std::string report = check_library(fs, n, refusing); !report.empty())
        return report;
    for (bad = 0; bad < n; ++bad)
        if (!install_closure(fs[bad], handler))
            return "cannot make its libffi closure";
    add_lib_dir(fs[0]);
    return "";
}

// luacpputils' state stays for the process, as the linkstub's does until
// unload.
__attribute__((destructor)) void stop_vm()
{
    linkpy::lua::close_lua(); // a no-op when no call started it
}

} // namespace

// The one state of the process, whichever stub library calls first.
void linkpy::lua::ensure_vm()
{
    std::call_once(vm_once, linkpy::lua::init_lua);
}

extern "C" LINKPY_UQ_API const char *linkpy_uq_callee_lang() { return "lua"; }

// From each stub library's constructor. A function liballocs cannot type,
// or LinkPy cannot marshal, refuses the load, as the auditor does: at
// start-up with exit(1), in a dlopen() by its report to the loader
// (bind_now, linkpy_uq_bind_pending).
extern "C" LINKPY_UQ_API void linkpy_uq_bind(const struct linkpy_uq_fn *fns, int n)
{
    const char *module = n > 0 ? fns[0].module : "?", *name = n > 0 ? fns[0].name : "?";
    try
    {
        // For the process's life: the closures point at them.
        auto *funcs = new Function[n];
        for (int i = 0; i < n; ++i)
        {
            Function &f = funcs[i];
            f.name = fns[i].name;
            f.module = fns[i].module;
            f.fn = fns[i].fn;
            f.slot = fns[i].slot;
        }
        const bool loading = in_dlopen();
        bool later = false;
        for (int i = 0; i < n && !later; ++i)
        {
            module = funcs[i].module;
            name = funcs[i].name;
            std::string e = resolve(funcs[i]);
            // Untyped under a live liballocs: dlopen() is loading this
            // library and liballocs hears of it only when that returns.
            later = !funcs[i].type && liballocs_live();
            if (e.empty())
                e = check_stub(funcs[i]);
            if (!e.empty() && !later && !loading)
                bind_failed(module, name, e.c_str());
        }
        later = later || (loading && force_lazy());
        if (later || loading)
        {
            // bind_lazily resolves again, and reports what failed.
            if (!(later ? defer : bind_now)(funcs, n, bind_lazily))
                bind_failed(module, name, "out of memory");
        }
        else
        {
            if (std::string report = check_library(funcs, n, "load"); !report.empty())
            {
                std::fputs(report.c_str(), stderr);
                std::exit(1);
            }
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
