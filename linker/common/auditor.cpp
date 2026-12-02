#include <link.h>
#include <unistd.h>
#include <string.h>
#include <cstdlib>
#include <iostream>
#include <algorithm>
#include <vector>
#include <map>
#include <filesystem>
#include <fstream>
#include <format>
#include <iterator>
#include <sstream>
#include <climits>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <pthread.h>
// One auditor source, two artifacts: audit.so embeds CPython (default), and
// audit_lua.so (built with -DLINKPY_LANG_LUA) embeds Lua. The codegen below is
// language-neutral -- only the embedded interpreter used by init/verify/finalize
// differs, abstracted behind lang_init()/lang_finalize()/verify_function().
#ifdef LINKPY_LANG_LUA
#include "luacpputils.hpp"
#else
#include "pycpputils.hpp"
#endif
#include "linkmap.hpp"
#include "dwarfmap.hpp"
#include "linkstub_cache.hpp"
#include <dlfcn.h>
#include <sys/wait.h>
#include <algorithm>
#include "hostgen.hpp"
#ifdef LINKPY_INJECT_STUBS
#include "codegen_inject.hpp" // DRAFT P3294 token-injection codegen back end
#endif

#define PY_VERIFY
#define TEMPLATE_DEFAULT_PATH "./template.cpp"
// #define ABORT_ON_PY_NOT_FOUND false

#ifdef LINKPY_LANG_LUA
static void lang_init() { linkpy::lua::init_lua(); }
static void lang_finalize() { linkpy::lua::close_lua(); }
[[maybe_unused]] static const char *LANG_NAME = "Lua";
// Namespace qualifier gen_code emits before run_function[_void], selecting the
// callee-language marshaller in the (possibly two-marshaller) linkstub TU.
static const char *CALLEE_NS = "linkpy::lua";
#else
// The auditor's interpreter and the program's (the linkstub's) are separate
// copies of libpython over separate copies of libc, one per link-map
// namespace, but they run on the same thread, and a thread's pthread
// thread-specific values live in its thread descriptor, which both libcs
// share; only the key tables are per libc. CPython up to 3.12 keeps the
// GIL-state thread state under a pthread key and deletes that key on
// finalisation without clearing the thread's value. The program's libc,
// whose key table is fresh, then hands out the same key with a matching
// sequence number, and the program's PyGILState_Ensure returns the
// auditor's freed thread state. So after finalising, the slots this libc just
// freed are overwritten with NULL under a new sequence number: keys are
// handed out lowest-free first, so creating keys reuses them.
static void clear_released_thread_specific_slots()
{
    constexpr int max_slots = 64;
    pthread_key_t keys[max_slots];
    int n = 0;
    for (; n < max_slots && pthread_key_create(&keys[n], nullptr) == 0; n++)
        pthread_setspecific(keys[n], nullptr);
    while (n > 0)
        pthread_key_delete(keys[--n]);
}
static void lang_init() { linkpy::py::init_py(); }
static void lang_finalize()
{
    Py_Finalize();
    clear_released_thread_specific_slots();
}
[[maybe_unused]] static const char *LANG_NAME = "Python";
static const char *CALLEE_NS = "linkpy::py";
#endif

// The stub decl-file language marker this auditor's callee corresponds to
// (FunLinkEntry::lang values are "py"/"lua"/"").
#ifdef LINKPY_LANG_LUA
static const char *CALLEE_LANG = "lua";
#else
static const char *CALLEE_LANG = "py";
#endif

// Host language of the audited process (env LINKPY_HOST_LANG): who *calls* the
// foreign functions. Default "c" keeps today's plain extern "C" surface;
// "python"/"lua" additionally make process_lmap emit host-language bindings
// (wrapper functions + module registration) into the linkstub so the host VM
// can call the callee VM through the C-struct ABI pivot.
enum class HostLang { C, Python, Lua };

// Opt-in for by-reference CROSS-language arguments (env LINKPY_CROSS_BYREF):
// pointer parameters cross as proxy handoffs -- the host wrapper extracts the
// raw address from the host VM's proxy, and the callee marshaller re-proxies
// it -- instead of being rejected. Needs the liballocs runtime and both proxy
// extensions at runtime, hence opt-in. Pointer returns stay rejected.
static bool cross_byref_enabled()
{
    const char *env = linkpy_getenv("LINKPY_CROSS_BYREF");
    return env != NULL && *env != '\0' && strcmp(env, "0") != 0;
}

static HostLang host_lang()
{
    const char *env = linkpy_getenv("LINKPY_HOST_LANG");
    if (env == NULL || *env == '\0' || strcmp(env, "c") == 0)
        return HostLang::C;
    if (strcmp(env, "python") == 0)
        return HostLang::Python;
    if (strcmp(env, "lua") == 0)
        return HostLang::Lua;
    std::cerr << "linkpy: ERROR: unknown LINKPY_HOST_LANG '" << env
              << "' (expected c, python or lua)" << std::endl;
    // Controlled fatal diagnostics exit() rather than abort(): the exit code is
    // deterministic and ctest's PASS_REGULAR_EXPRESSION can assert on the
    // message (a SIGABRT would be reported as an exception instead).
    exit(1);
}

#ifdef DEBUG
std::vector<FunLinkEntry> linkmap;
#endif


bool INIT = false;

std::string g_workdir;

static void cleanup_workdir()
{
    if (!g_workdir.empty())
    {
        std::error_code ec;
        std::filesystem::remove_all(g_workdir, ec);
    }
}

static const std::string &linkstub_workdir()
{
    if (g_workdir.empty())
    {
        std::error_code ec;
        const char *tmpdir = linkpy_getenv("TMPDIR");
        std::filesystem::path base = (tmpdir != nullptr && *tmpdir != '\0')
                                         ? std::filesystem::path(tmpdir)
                                         : std::filesystem::temp_directory_path(ec);
        if (ec)
            base = "/tmp";
        std::string tmpl = (base / "linkpy.XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data()) != nullptr)
        {
            g_workdir = buf.data();
            atexit(cleanup_workdir);
        }
        else
        {
            // Couldn't make a private dir; fall back to the temp root so we still
            // compile somewhere rather than failing outright (no auto-cleanup then).
            g_workdir = base.string();
        }
#ifdef DEBUG
        std::cout << "linkpy work dir: " << g_workdir << std::endl;
#endif
    }
    return g_workdir;
}

// `s` as a C string literal, quotes included.
static std::string c_string_literal(const std::string &s)
{
    std::string lit = "\"";
    for (char c : s)
    {
        if (c == '"' || c == '\\')
            lit += '\\';
        lit += c;
    }
    return lit + '"';
}

// Emit one trampoline. `first_line` is the line of the output file it starts
// on and `stub_file` the name the linkstub is compiled under: a DEBUG build of
// the linkstub attributes the run_function call to the callee's definition
// (FunLinkEntry::source_file/source_line) with #line, then hands the lines
// after it back to the linkstub.
void gen_code(std::ostream &out, const FunLinkEntry &fun, std::size_t first_line,
              const std::string &stub_file)
{
    const std::size_t paramc = fun.params.size();

    // The trampoline forwards to run_function<T> (or run_function_void for void)
    // with its call-site record: one static per trampoline holding the module
    // and function names it was generated with, which the marshaller fills
    // with what it needs to resolve the callable cheaply on every call.
    // Build the call expression in a single buffer, appending in place.
    std::string call;
    auto it = std::back_inserter(call);
    if (fun.return_type == "void")
        std::format_to(it, R"({}::run_function_void(site, {})", CALLEE_NS, paramc);
    else
        std::format_to(it, R"(return {}::run_function<{}>(site, {})", CALLEE_NS, fun.return_type, paramc);
    if (paramc > 0)
        std::format_to(it, ", {}", fun.params_args());
    call += ')';

    std::string text = std::format(R"(extern "C" {} {}({})
{{
#ifdef DEBUG
    printf("Hello from {}!\n");
#endif
    static {}::CallSite site{{"{}", "{}"}};
)",
                                   fun.return_type, fun.name, fun.params_decl(), fun.name,
                                   CALLEE_NS, fun.module_name, fun.name);
    if (!fun.source_file.empty() && fun.source_line > 0)
    {
        // The call is written twice so the #line directly precedes it: a
        // directive numbers the line after it. The second #line numbers the
        // #else line with its own line number in this file.
        std::format_to(std::back_inserter(text), "#ifdef DEBUG\n#line {} {}\n    {};\n",
                       fun.source_line, c_string_literal(fun.source_file), call);
        const std::size_t else_line = first_line + std::ranges::count(text, '\n') + 1;
        std::format_to(std::back_inserter(text), "#line {} {}\n#else\n    {};\n#endif\n",
                       else_line, c_string_literal(stub_file), call);
    }
    else
        std::format_to(std::back_inserter(text), "    {};\n", call);
    text += "}\n\n";
    out << text;
}

// Record where fun's callee is defined, when that is a file on disk: the path
// absolute (the linkstub is compiled in its own directory), not a pseudo-file
// such as "<string>".
static void set_source_location(FunLinkEntry &fun, const std::string &file, int line)
{
    std::error_code ec;
    if (line <= 0 || !std::filesystem::is_regular_file(file, ec))
        return;
    std::filesystem::path abs = std::filesystem::absolute(file, ec);
    if (ec)
        return;
    fun.source_file = abs.lexically_normal().string();
    fun.source_line = line;
}

#ifndef LINKPY_LANG_LUA
// The file and first line of a Python function's definition, from its code
// object; nothing for a callable without one (a builtin, a callable object).
static void python_source_location(PyObject *func, FunLinkEntry &fun)
{
    PyObject *code = PyObject_GetAttrString(func, "__code__");
    PyObject *filename = code != NULL ? PyObject_GetAttrString(code, "co_filename") : NULL;
    PyObject *firstline = code != NULL ? PyObject_GetAttrString(code, "co_firstlineno") : NULL;
    if (filename != NULL && firstline != NULL && PyUnicode_Check(filename) && PyLong_Check(firstline))
    {
        const char *file = PyUnicode_AsUTF8(filename);
        const long line = PyLong_AsLong(firstline);
        if (file != NULL && line > 0 && line <= INT_MAX)
            set_source_location(fun, file, static_cast<int>(line));
    }
    PyErr_Clear();
    Py_XDECREF(firstline);
    Py_XDECREF(filename);
    Py_XDECREF(code);
}
#endif

void verify_function(FunLinkEntry &fun)
{
    // Search the embedded interpreter for fun.name in module fun.module_name; if
    // found, set fun.is_loaded so the link-time report can flag a stub whose
    // implementation is missing. The actual marshalling happens later in the
    // JIT-compiled linkstub, in a separate VM.
#ifdef LINKPY_LANG_LUA
    if (linkpy::lua::function_exists(linkpy::lua::lua_state(), fun.module_name, fun.name))
    {
        fun.is_loaded = true;
        std::string file;
        int line = 0;
        if (linkpy::lua::function_source(linkpy::lua::lua_state(), fun.module_name, fun.name,
                                         file, line))
            set_source_location(fun, file, line);
    }
#ifdef ABORT_ON_PY_NOT_FOUND
    else
        abort();
#endif
#else
    PyObject *pModule = linkpy::py::import_module(fun.module_name.c_str());
    if (pModule == NULL)
    {
        PyErr_Print();
#ifdef ABORT_ON_PY_NOT_FOUND
        abort();
#endif
        return;
    }
    PyObject *pFunc = linkpy::py::import_function(pModule, fun.name.c_str());
    if (pFunc == NULL)
    {
        PyErr_Print();
#ifdef ABORT_ON_PY_NOT_FOUND
        abort();
#endif
        return;
    }
    fun.is_loaded = true;
    python_source_location(pFunc, fun);
#endif
}

int compile_stubs()
{
    const char *build_cmd = linkpy_getenv("LINKSTUB_BUILD_CMD");
    std::string command = "cd '" + linkstub_workdir() + "' && ";
    command += (build_cmd != NULL) ? build_cmd : "make liblinkstub";

    // Quiet by default: the compiler's chatter goes away, its diagnostics
    // (stderr) stay, because a failed JIT compile must be explainable.
#ifndef DEBUG
    command += " >/dev/null";
#endif

    // The build command shells out to a compiler, which must see neither the
    // auditor (LD_AUDIT) nor a liballocs LD_PRELOAD (its syscall trapping
    // crashes cc1plus): the child gets the captured environment without them.
    std::vector<std::string> env = linkpy_child_environment({"LD_AUDIT", "LD_DEBUG", "LD_PRELOAD"});
    std::vector<char *> envp;
    for (auto &entry : env)
        envp.push_back(entry.data());
    envp.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0)
    {
        const char *argv[] = {"/bin/sh", "-c", command.c_str(), nullptr};
        execve("/bin/sh", const_cast<char **>(argv), envp.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// The directory holding the stub init library (INIT_DWARF_PATH names it), or
// "" when unknown.
static std::string init_lib_dir()
{
    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    if (dwarf_path == NULL)
        return "";
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(dwarf_path, ec);
    if (ec)
        return "";
    return p.parent_path().string();
}

// Build the link map from the DWARF embedded in the stub init library, whose
// path is supplied via INIT_DWARF_PATH (set by the build harness, mirroring
// TEMPLATE_PATH / LINKSTUB_BUILD_CMD). DWARF is the sole source of types; the
// former signatures.lmap text fallback has been removed.
std::vector<FunLinkEntry> load_linkmap()
{
    std::vector<FunLinkEntry> linkmap;

    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    if (dwarf_path != NULL && std::filesystem::exists(dwarf_path))
    {
        linkmap = load_dwarf_map(dwarf_path);
#ifdef DEBUG
        std::cout << "Loaded " << linkmap.size()
                  << " function(s) from DWARF in " << dwarf_path << std::endl;
#endif
    }

#ifdef PY_VERIFY
    for (auto &entry : linkmap)
        verify_function(entry);
#endif

    return linkmap;
}

void process_lmap(const std::string &path, const std::string &templatepath, const std::string& outpath)
{
#ifndef DEBUG
    auto linkmap = load_linkmap();
#else
    linkmap = load_linkmap();
    std::cout << "Linkmap:" << std::endl;
    for (const auto &entry : linkmap)
    {
        std::cout << entry.to_string() << std::endl;
    }
#endif

    // The linkstub is single-callee-language: every DWARF entry must carry this
    // auditor's marker. A mixed init library would need per-entry marshaller
    // dispatch, which v1 does not generate.
    for (const auto &entry : linkmap)
    {
        if (!entry.lang.empty() && entry.lang != CALLEE_LANG)
        {
            std::cerr << "linkpy: ERROR: " << entry.module_name << "." << entry.name
                      << " comes from a ." << entry.lang << ". stub but this auditor embeds "
                      << LANG_NAME << "; mixed-language init libraries are not supported"
                      << std::endl;
            exit(1);
        }
    }

    const HostLang host = host_lang();
    if (host != HostLang::C)
    {
#ifdef LINKPY_LANG_LUA
        const bool same_lang = (host == HostLang::Lua);
#else
        const bool same_lang = (host == HostLang::Python);
#endif
        if (same_lang)
        {
            std::cerr << "linkpy: ERROR: LINKPY_HOST_LANG matches the callee language ("
                      << LANG_NAME << "); a same-language linkstub would alias two "
                         "interpreters in one process" << std::endl;
            exit(1);
        }
        // Default crossing is by value only (pointer params reject); with
        // LINKPY_CROSS_BYREF pointer params cross as proxy handoffs instead.
        // Reject offending signatures up front -- all of them, so the user
        // sees the full list before the exit.
        const bool allow_byref = cross_byref_enabled();
        bool rejected = false;
        for (const auto &entry : linkmap)
        {
            std::string reason = cross_reject_reason(entry, allow_byref);
            if (!reason.empty())
            {
                std::cerr << "linkpy: ERROR: cross-language call "
                          << entry.module_name << "." << entry.name << ": " << reason
                          << "; by-reference does not cross language boundaries (v1) -- "
                             "only scalars, char* strings and by-value structs may cross"
                          << std::endl;
                rejected = true;
            }
        }
        if (rejected)
            exit(1);
    }

    // The trampolines name struct types by value (e.g. `struct Point`), so their
    // definitions must precede them. Recover them from the same stub-library
    // DWARF the link map came from.
    std::vector<StructDef> structs;
    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    if (dwarf_path != NULL && std::filesystem::exists(dwarf_path))
        structs = load_dwarf_structs(dwarf_path);

#ifdef LINKPY_INJECT_STUBS
    // DRAFT alternative: emit a compile-time descriptor + a single consteval
    // block; linkpy::inject_stubs() expands it into the struct definitions and
    // trampolines via P3294 token-sequence injection at linkstub's compile time,
    // replacing the printed-source codegen below. Downstream is identical.
    if (host != HostLang::C)
    {
        std::cerr << "linkpy: ERROR: LINKPY_INJECT_STUBS does not support "
                     "host-language bindings (LINKPY_HOST_LANG != c)" << std::endl;
        exit(1);
    }
    (void) gen_code; // unused on this path
    write_linkstub_injected(templatepath, outpath, linkmap, structs);
#else
    std::ifstream in(templatepath);
    // Built in memory, so each trampoline knows the line it starts on.
    std::ostringstream out;
    // The stub library's directory is on the embedded interpreter's module
    // search path (like `src`): an installed language module keeps its
    // scripting half next to its init library, with no PYTHONPATH to set.
    const std::string init_dir = init_lib_dir();
    if (!init_dir.empty())
        out << "#define LINKPY_INIT_LIB_DIR \"" << init_dir << "\"\n";
    out << in.rdbuf();
    in.close();
    out << std::endl;

    // When the host is a VM, splice in the host-language prologue right after
    // the callee template, so both marshallers are in scope before any
    // generated code. The prologue must not start a VM or define constructors
    // (see template_host_py.cpp / template_host_lua.cpp).
    if (host != HostLang::C)
    {
        const char *host_template = linkpy_getenv("HOST_TEMPLATE_PATH");
        if (host_template == NULL || !std::filesystem::exists(host_template))
        {
            std::cerr << "linkpy: ERROR: LINKPY_HOST_LANG is set but "
                         "HOST_TEMPLATE_PATH does not name a readable file"
                      << std::endl;
            exit(1);
        }
        std::ifstream hin(host_template);
        out << hin.rdbuf();
        out << std::endl;
    }

    // Emit the recovered struct definitions ahead of the generated trampolines.
    for (const auto &sd : structs)
    {
        out << "struct " << sd.name << "\n{\n";
        for (const auto &field : sd.fields)
            out << "    " << field.first << ' ' << field.second << ";\n";
        out << "};\n\n";
    }

    // The name the build command compiles the linkstub under (it runs in the
    // work directory), for the #line directives that hand lines back to it.
    const std::string stub_file = std::filesystem::path(outpath).filename().string();
    for (const auto &entry : linkmap)
    {
        gen_code(out, entry, 1 + std::ranges::count(out.view(), '\n'), stub_file);
    }

    // Host-language wrappers + registration come last: they call the extern
    // "C" trampolines above by name.
    if (host == HostLang::Python)
        gen_host_python(out, linkmap);
    else if (host == HostLang::Lua)
        gen_host_lua(out, linkmap);

    std::ofstream(outpath) << out.view();
#endif
}

int init()
{
#ifdef DEBUG
    std::cout << "Linker looked for libinit, initialising\n";
#endif
    lang_init();

#ifndef LINKPY_LANG_LUA
    PyObject *sysPath = PySys_GetObject("path");
    PyList_Append(sysPath, PyUnicode_FromString("."));
    {
        const std::string init_dir = init_lib_dir();
        if (!init_dir.empty())
            PyList_Append(sysPath, PyUnicode_FromString(init_dir.c_str()));
    }
    // This interpreter's libc may no longer see PYTHONPATH (see la_version);
    // give it the captured one, in order, ahead of the defaults.
    const char *pythonpath = linkpy_getenv("PYTHONPATH");
    if (pythonpath != nullptr)
    {
        std::string entries(pythonpath);
        std::vector<std::string> list;
        std::size_t start = 0;
        while (start <= entries.size())
        {
            std::size_t colon = entries.find(':', start);
            if (colon == std::string::npos)
                colon = entries.size();
            if (colon > start)
                list.push_back(entries.substr(start, colon - start));
            start = colon + 1;
        }
        for (auto it = list.rbegin(); it != list.rend(); ++it)
            PyList_Insert(sysPath, 0, PyUnicode_FromString(it->c_str()));
    }
#endif
    std::string template_path;
    const char *template_env = linkpy_getenv("TEMPLATE_PATH");

    if (template_env != NULL)
    {
        template_path = std::string(template_env);
    }  else {
        template_path = TEMPLATE_DEFAULT_PATH;
    }
    
    process_lmap(".", template_path, linkstub_workdir() + "/linkstub.cpp");

    if (compile_stubs() != 0)
    {
        std::cerr << "linkpy: failed to compile the linkstub" << std::endl;
        return 0;
    }
#ifdef DEBUG
    else
    {
        std::cout << "Compiled linkstub" << std::endl;
    }
#endif

    lang_finalize();
    return 1;
}

static std::string g_linkstub_path;

// A file the build command names, as cache-key material: its contents while
// it is small (the marshaller's sources and headers, the user's headers: what
// gets edited, keyed exactly), its path, size and modification time once it
// is large (libraries and the like, keyed as the compiler binary is). Hashing
// a few megabytes on every process start was most of a cache-hit start.
constexpr std::uintmax_t LINKSTUB_HASH_MAX_BYTES = 64 * 1024;
static std::string linkstub_file_material(const std::filesystem::path &p)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec || size <= LINKSTUB_HASH_MAX_BYTES)
        return "@" + p.string();
    const auto written = std::filesystem::last_write_time(p, ec).time_since_epoch().count();
    return "stat:" + p.string() + ":" + std::to_string(size) + ":" + std::to_string(written);
}

// glibc before 2.36 (bug 29078, fixed upstream by "dlfcn: Do not use
// rtld_active () to determine ld.so state") cannot run dladdr, dlopen and the
// other dlfcn functions from an audit module while the process is starting:
// they see ld.so as not yet active, call through a hook that is still NULL and
// crash. The linkstub is located then (la_objsearch for libinit.so), so there
// the auditor finds its own image without the loader: through __ehdr_start,
// the linker-defined symbol at its own ELF header (what dladdr reports as
// dli_fbase), and through /proc/self/maps for the file that is mapped there.
// Some 2.35 builds carry the fix as a backport; for them this is merely
// unnecessary, and gives the same answers.
#if defined(__GLIBC__) && !__GLIBC_PREREQ(2, 36)
#define LINKPY_SELF_WITHOUT_DLADDR 1
extern "C" const ElfW(Ehdr) __ehdr_start;

// The file mapped at `addr`, from /proc/self/maps, or "" when none is.
static std::string mapped_file_at(const void *addr)
{
    const auto where = reinterpret_cast<std::uintptr_t>(addr);
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line))
    {
        // start-end perms offset dev inode [path]
        std::uintptr_t start = 0, end = 0;
        int path_at = -1;
        if (std::sscanf(line.c_str(), "%" SCNxPTR "-%" SCNxPTR " %*s %*s %*s %*s %n", &start, &end, &path_at) < 2
            || where < start || where >= end)
            continue;
        return path_at >= 0 && path_at < static_cast<int>(line.size()) && line[path_at] == '/'
                   ? line.substr(path_at)
                   : "";
    }
    return "";
}
#endif

// Everything the generated linkstub depends on, for the cache key: the
// auditor itself (its code generator), the VM template(s), the stub library's
// DWARF (signatures and struct layouts) and the build command.
static std::vector<std::string> linkstub_cache_material()
{
    std::vector<std::string> m;
    m.push_back("linkpy-linkstub-cache-1");
    m.push_back(LANG_NAME);
    // The auditor itself (its code generator) by its build-id, which the
    // linker derived from its contents; hashing the file instead was most of a
    // cache-hit start once the binary carried debug info.
#ifdef LINKPY_SELF_WITHOUT_DLADDR
    const std::string build_id = linkstub_cache_build_id_at(&__ehdr_start);
#else
    const std::string build_id = linkstub_cache_build_id(reinterpret_cast<void *>(&init));
#endif
    if (!build_id.empty())
        m.push_back("auditor-build-id:" + build_id);
    else
    {
#ifdef LINKPY_SELF_WITHOUT_DLADDR
        const std::string self = mapped_file_at(&__ehdr_start);
        if (!self.empty())
            m.push_back("@" + self);
#else
        Dl_info self;
        if (dladdr(reinterpret_cast<void *>(&init), &self) != 0 && self.dli_fname != nullptr)
            m.push_back(std::string("@") + self.dli_fname);
#endif
    }
    const char *tmpl = linkpy_getenv("TEMPLATE_PATH");
    m.push_back(std::string("@") + (tmpl != nullptr ? tmpl : TEMPLATE_DEFAULT_PATH));
    const char *host = linkpy_getenv("LINKPY_HOST_LANG");
    m.push_back(host != nullptr ? host : "");
    const char *host_tmpl = linkpy_getenv("HOST_TEMPLATE_PATH");
    m.push_back(host_tmpl != nullptr ? std::string("@") + host_tmpl : "");
    const char *dwarf = linkpy_getenv("INIT_DWARF_PATH");
    m.push_back(dwarf != nullptr ? std::string("@") + dwarf : "");
    const char *cmd = linkpy_getenv("LINKSTUB_BUILD_CMD");
    const std::string command = cmd != nullptr ? cmd : "make liblinkstub";
    m.push_back(command);
    m.push_back(init_lib_dir());

    // The build command names sources it compiles (the marshaller) and
    // include directories (the marshaller's and Python's headers): their
    // contents are part of the key, as is the compiler binary itself.
    std::error_code ec;
    std::vector<std::string> tokens;
    {
        std::size_t start = 0;
        while (start <= command.size())
        {
            std::size_t sp = command.find(' ', start);
            if (sp == std::string::npos)
                sp = command.size();
            if (sp > start)
                tokens.push_back(command.substr(start, sp - start));
            start = sp + 1;
        }
    }
    for (std::size_t i = 0; i < tokens.size(); i++)
    {
        const std::string &tok = tokens[i];
        if (i == 0)
        {
            std::filesystem::path compiler = tok;
            if (tok.find('/') == std::string::npos)
            {
                const char *path = linkpy_getenv("PATH");
                std::string dirs = path != nullptr ? path : "/usr/bin:/bin";
                std::size_t s = 0;
                while (s <= dirs.size())
                {
                    std::size_t c = dirs.find(':', s);
                    if (c == std::string::npos)
                        c = dirs.size();
                    std::filesystem::path candidate = std::filesystem::path(dirs.substr(s, c - s)) / tok;
                    if (std::filesystem::is_regular_file(candidate, ec))
                    {
                        compiler = candidate;
                        break;
                    }
                    s = c + 1;
                }
            }
            if (std::filesystem::is_regular_file(compiler, ec))
            {
                const auto size = std::filesystem::file_size(compiler, ec);
                const auto written = std::filesystem::last_write_time(compiler, ec).time_since_epoch().count();
                m.push_back("compiler:" + compiler.string() + ":" + std::to_string(size) + ":"
                            + std::to_string(written));
            }
            continue;
        }
        if (tok.compare(0, 2, "-I") == 0 && tok.size() > 2)
        {
            for (const auto &entry : std::filesystem::directory_iterator(tok.substr(2), ec))
            {
                const std::string ext = entry.path().extension().string();
                if ((ext == ".h" || ext == ".hpp") && entry.is_regular_file(ec))
                    m.push_back(linkstub_file_material(entry.path()));
            }
            ec.clear();
            continue;
        }
        if (tok[0] != '-' && std::filesystem::is_regular_file(tok, ec))
            m.push_back(linkstub_file_material(tok));
        ec.clear();
    }
    std::sort(m.begin() + 1, m.end()); // directory order is not stable; the set is
    return m;
}

// The linkstub to hand the loader: a cached one when this exact generation
// has been compiled before on this machine, otherwise a fresh JIT compile
// (init), stored for the next process.
static std::string linkstub_locate()
{
    const bool caching = !linkstub_cache_dir().empty();
    const std::string key = caching ? linkstub_cache_key(linkstub_cache_material()) : "";
    std::string path = caching ? linkstub_cache_lookup(key) : "";
    if (!path.empty())
    {
#ifdef DEBUG
        std::cout << "linkpy: linkstub cache hit " << path << std::endl;
#endif
        return path;
    }
    // On a cold cache the first process compiles under the key's lock; the
    // others block on it and then find the entry.
    const int lock = caching ? linkstub_cache_lock(key) : -1;
    if (lock >= 0)
    {
        path = linkstub_cache_lookup(key);
        if (!path.empty())
        {
            linkstub_cache_unlock(lock);
            return path;
        }
    }
    const std::string built = linkstub_workdir() + "/liblinkstub.so";
    if (init() == 0)
    {
        linkstub_cache_unlock(lock);
        return built; // missing; the loader reports it, as before
    }
    path = caching ? linkstub_cache_store(key, built, linkstub_workdir() + "/linkstub.cpp") : "";
    linkstub_cache_unlock(lock);
    return path.empty() ? built : path;
}

extern char **environ;

unsigned int la_version(unsigned int version)
{
    // la_version runs when the process starts, while the environment block is
    // still intact: everything the auditor reads from the environment later
    // comes from this snapshot (linkpy_getenv), see linkstub_cache.hpp.
    linkpy_capture_environment(environ);
    return LAV_CURRENT;
}

static bool is_init_lib(const char *name)
{
    return std::filesystem::path(name).filename() == "libinit.so";
}

char *la_objsearch(const char *name, uintptr_t *cookie, unsigned int flag)
{
    if (is_init_lib(name))
    {
        if (!INIT)
        {
            g_linkstub_path = linkstub_locate();
            INIT = true;
        }
        char *new_name = new char[g_linkstub_path.length() + 1];
        strcpy(new_name, g_linkstub_path.c_str());
        return new_name;
    }
    return (char *)name;
}

#ifdef DEBUG
uintptr_t *liblinkstub = NULL;

std::vector<std::string> get_symbols_from_link_map(link_map *map)
{
    ElfW(Dyn) *dyn = map->l_ld;
    ElfW(Sym) *symtab = nullptr;
    const char *strtab = nullptr;
    size_t syment = sizeof(ElfW(Sym));
    size_t strsz = 0;

    for (; dyn->d_tag != DT_NULL; ++dyn)
    {
        switch (dyn->d_tag)
        {
        case DT_SYMTAB:
            symtab = reinterpret_cast<ElfW(Sym) *>(dyn->d_un.d_ptr);
            break;
        case DT_STRTAB:
            strtab = reinterpret_cast<const char *>(dyn->d_un.d_ptr);
            break;
        case DT_SYMENT:
            syment = dyn->d_un.d_val;
            break;
        case DT_STRSZ:
            strsz = dyn->d_un.d_val;
            break;
        }
    }

    if (!symtab || !strtab)
    {
        std::cerr << "Failed to locate symbol or string table.\n";
        return {};
    }

    std::vector<std::string> symbolnames;

    size_t i = 0;
    while (true)
    {
        ElfW(Sym) *sym = reinterpret_cast<ElfW(Sym) *>(
            reinterpret_cast<char *>(symtab) + i * syment);

        // Heuristic: stop if we go beyond the string table
        if (reinterpret_cast<const char *>(sym) >= strtab)
            break;

        const char *name = strtab + sym->st_name;
        if (sym->st_name != 0 && name && name[0] != '\0' && name[0] != '_')
        {
            symbolnames.push_back(name);
        }

        ++i;
    }
    return symbolnames;
}

std::vector<std::string> symbols;

unsigned int la_objopen(struct link_map *map, Lmid_t lmid, uintptr_t *cookie)
{
    if (strcmp(map->l_name, "") == 0)
    {
        return LA_FLG_BINDFROM;
    }
    if (strcmp(map->l_name + strlen(map->l_name) - strlen("liblinkstub.so"), "liblinkstub.so") == 0)
    {
        liblinkstub = cookie;

        std::cout << "Linker found liblinkstub! " << cookie << " Yay!\n";
        std::cout << "Liblinkstub at 0x" << std::hex << map->l_addr << " 0x" << std::hex << map->l_ld->d_un.d_val << std::endl;
        symbols = get_symbols_from_link_map(map);
        // print out symbols that are in symbols and in link map
        std::cout << "Foreign Functions in liblinkstub:" << std::endl;
        for (const auto &symbol : symbols)
        {
            auto fn = find_function(linkmap, symbol);
            if(fn != nullptr)
            {
                std::cout << LANG_NAME << " foreign function:" << fn->module_name <<"." << fn->name << std::endl;
            } else {
                std::cout << "Junk symbol: " << symbol << std::endl;
            }
        }

    
        return LA_FLG_BINDTO;
    }
    return 0;
}

unsigned int la_objclose(uintptr_t *cookie)
{
    if (cookie == liblinkstub)
    {
        std::cout << "Linker closing liblinkstub! Bye!\n";
        return 0;
    }
    return 0;
}

uintptr_t la_symbind64(Elf64_Sym *sym, unsigned int ndx, uintptr_t *refcook, uintptr_t *defcook, unsigned int *flags, const char *symname)
{
    auto fn = find_function(linkmap, symname);
    if ( fn != nullptr)
    {
        std::cout<< "Linker is binding function " << symname << ".  This is a " << LANG_NAME << " function!" << std::endl;
        std::cout << fn->to_string() << " ";
        if(!fn->is_loaded){
            std::cout << "Function " << fn->module_name << "." << fn->name << " is not loaded, should crash or abort" << std::endl;
        } else {
            std::cout << "Function " << fn->module_name << "." << fn->name << " is loaded, all good" << std::endl;
        }
    }

    return sym->st_value;
}
#endif