#include <cerrno>
#include <unistd.h>
#include <string.h>
#include <sys/wait.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <format>
#include <iterator>
#include <set>
#include <sstream>
#include <vector>
#include "linkgen.hpp"
#include "dwarfmap.hpp"
#include "hostgen.hpp"
#include "linkstub_cache.hpp"
#ifdef DEBUG
#include <iostream>
#endif

namespace linkpy::gen {

// Namespace qualifier gen_code emits before run_function[_void], selecting the
// callee-language marshaller in the (possibly two-marshaller) linkstub TU.
const char *callee_ns(Callee c) { return c == Callee::Lua ? "linkpy::lua" : "linkpy::py"; }
const char *callee_marker(Callee c) { return c == Callee::Lua ? "lua" : "py"; }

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
static void gen_code(std::ostream &out, const FunLinkEntry &fun, std::size_t first_line,
                     const std::string &stub_file, const char *CALLEE_NS)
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

std::string init_lib_dir(const std::string &dwarf_path)
{
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(dwarf_path, ec);
    if (ec)
        return "";
    return p.parent_path().string();
}

// Build the link map from the DWARF embedded in the stub init library. DWARF
// is the sole source of types; the former signatures.lmap text fallback has
// been removed.
std::vector<FunLinkEntry> load_linkmap(const std::string &dwarf_path)
{
    std::vector<FunLinkEntry> linkmap;

    std::error_code ec;
    if (!dwarf_path.empty() && std::filesystem::exists(dwarf_path, ec))
    {
        linkmap = load_dwarf_map(dwarf_path);
#ifdef DEBUG
        std::cout << "Loaded " << linkmap.size()
                  << " function(s) from DWARF in " << dwarf_path << std::endl;
#endif
    }

    return linkmap;
}

std::string validate(const std::vector<FunLinkEntry> &linkmap, const Options &opts)
{
    std::ostringstream err;
    const char *LANG_NAME = lang_name(opts.callee);

    // The linkstub is single-callee-language: every DWARF entry must carry this
    // callee's marker. A mixed init library would need per-entry marshaller
    // dispatch, which v1 does not generate.
    for (const auto &entry : linkmap)
    {
        if (!entry.lang.empty() && entry.lang != callee_marker(opts.callee))
        {
            err << "linkpy: ERROR: " << entry.module_name << "." << entry.name
                << " comes from a ." << entry.lang << ". stub but this auditor embeds "
                << LANG_NAME << "; mixed-language init libraries are not supported"
                << std::endl;
            return err.str();
        }
    }

    bool refused = false;
    for (const auto &entry : linkmap)
    {
        std::string why = entry.refusal;
        if (why.empty() && entry.returns_tagged && (opts.callee != Callee::Python || opts.host != Host::C))
            why = "return type '" + entry.return_type + "': tagged structs are only supported from Python to C";
        if (why.empty() && !entry.new_value.empty() && (opts.callee != Callee::Python || opts.host != Host::C))
            why = entry.new_value + " is only passed from C to Python";
        if (why.empty())
            continue;
        err << "linkpy: ERROR: " << entry.module_name << "." << entry.name << ": " << why << std::endl;
        refused = true;
    }
    if (const auto casts = load_dwarf_casts(opts.dwarf_path))
    {
        const bool supported = opts.callee == Callee::Python && opts.host == Host::C;
        for (const CastType &cast : *casts)
        {
            const std::string why = !cast.refusal.empty() ? cast.refusal
                                  : supported ? "" : "linkpy_cast is only supported from C to Python";
            if (!why.empty())
                err << "linkpy: ERROR: " << cast.name << ": " << why << std::endl;
            refused |= !why.empty();
        }
        for (const DeclaredName &name : load_dwarf_names(opts.dwarf_path))
        {
            if (!name.refusal.empty())
                err << "linkpy: ERROR: " << name.module << "." << name.name << ": " << name.refusal << std::endl;
            refused |= !name.refusal.empty();
        }
        if (!supported && !refused)
        {
            err << "linkpy: ERROR: linkpy_dlfcn.h is only supported from C to Python" << std::endl;
            refused = true;
        }
    }
    if (refused)
        return err.str();

    if (opts.host != Host::C)
    {
        const bool same_lang = (opts.host == Host::Lua) == (opts.callee == Callee::Lua);
        if (same_lang)
        {
            err << "linkpy: ERROR: LINKPY_HOST_LANG matches the callee language ("
                << LANG_NAME << "); a same-language linkstub would alias two "
                   "interpreters in one process" << std::endl;
            return err.str();
        }
        // Default crossing is by value only (pointer params reject); with
        // cross_byref pointer params cross as proxy handoffs instead.
        // Reject offending signatures up front -- all of them, so the user
        // sees the full list before the exit.
        bool rejected = false;
        for (const auto &entry : linkmap)
        {
            std::string reason = cross_reject_reason(entry, opts.cross_byref);
            if (!reason.empty())
            {
                err << "linkpy: ERROR: cross-language call "
                    << entry.module_name << "." << entry.name << ": " << reason
                    << "; by-reference does not cross language boundaries (v1) -- "
                       "only scalars, char* strings and by-value structs may cross"
                    << std::endl;
                rejected = true;
            }
        }
        if (rejected)
            return err.str();
    }
    return "";
}

std::string generate(const std::vector<FunLinkEntry> &linkmap, const Options &opts,
                     const std::string &outpath)
{
    std::string bad = validate(linkmap, opts);
    if (!bad.empty())
        return bad;

    // The trampolines name struct types by value (e.g. `struct Point`), so their
    // definitions must precede them. Recover them from the same stub-library
    // DWARF the link map came from.
    std::vector<StructDef> structs;
    const std::optional<std::vector<CastType>> casts = load_dwarf_casts(opts.dwarf_path);
    std::error_code ec;
    if (!opts.dwarf_path.empty() && std::filesystem::exists(opts.dwarf_path, ec))
        structs = load_dwarf_structs(opts.dwarf_path);

    std::ifstream in(opts.template_path);
    // Built in memory, so each trampoline knows the line it starts on.
    std::ostringstream out;
    // The stub library's directory is on the embedded interpreter's module
    // search path (like `src`): an installed language module keeps its
    // scripting half next to its init library, with no PYTHONPATH to set.
    if (opts.init_dir == InitDir::Fixed && !opts.init_dir_path.empty())
        out << "#define LINKPY_INIT_LIB_DIR " << c_string_literal(opts.init_dir_path) << "\n";
    // Found at run time: the directory of the loaded linkstub, wherever it was
    // installed, computed at the first use (the first call, in the templates).
    // When it cannot be found, the directory it was built in (init_dir_path).
    else if (opts.init_dir == InitDir::Runtime)
        out << "#include <dlfcn.h>\n#include <limits.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string>\n"
               "static const char *linkpy_init_lib_dir()\n{\n"
               "    static const std::string dir = []() -> std::string {\n"
               "        const char *built = " << c_string_literal(opts.init_dir_path) << R"cc(;
        Dl_info info;
        if (dladdr((void *) &linkpy_init_lib_dir, &info) == 0 || info.dli_fname == nullptr)
        {
            fprintf(stderr, "linkpy: WARNING: dladdr failed for the linkstub; searching %s for modules\n", built);
            return built;
        }
        std::string d = info.dli_fname;
        const std::size_t slash = d.rfind('/');
        d = slash == std::string::npos ? "." : slash == 0 ? "/" : d.substr(0, slash);
        char real[PATH_MAX];
        if (realpath(d.c_str(), real) == nullptr)
        {
            fprintf(stderr, "linkpy: WARNING: cannot resolve the linkstub's directory %s; searching %s for modules\n", d.c_str(), built);
            return built;
        }
        return real;
    }();
    return dir.c_str();
}
#define LINKPY_INIT_LIB_DIR linkpy_init_lib_dir()
)cc";
    out << in.rdbuf();
    in.close();
    out << std::endl;
    if (std::ranges::any_of(linkmap, &FunLinkEntry::takes_functions))
        out << "#include <pyobject.hpp>\n";
    if (casts)
        out << "#include <pydlfcn.hpp>\n";
    else if (std::ranges::any_of(linkmap, &FunLinkEntry::returns_closure))
        out << "#include <pyclosure.hpp>\n";
    else if (opts.callee == Callee::Python)
        out << R"(extern "C" void linkpy_release(void (*fn)(void))
{
    if (fn == nullptr)
        return;
    std::optional<linkpy::py::GilGuard> gil;
    if (Py_IsInitialized())
        gil.emplace();
    if (!linkpy::py::release_bytes(reinterpret_cast<void *>(fn)))
        fprintf(stderr, "linkpy: ERROR: linkpy_release: not something LinkPy returned\n");
}
)";

    // When the host is a VM, splice in the host-language prologue right after
    // the callee template, so both marshallers are in scope before any
    // generated code. The prologue must not start a VM or define constructors
    // (see template_host_py.cpp / template_host_lua.cpp).
    if (opts.host != Host::C)
    {
        if (opts.host_template_path.empty() || !std::filesystem::exists(opts.host_template_path, ec))
            return "linkpy: ERROR: LINKPY_HOST_LANG is set but "
                   "HOST_TEMPLATE_PATH does not name a readable file\n";
        std::ifstream hin(opts.host_template_path);
        out << hin.rdbuf();
        out << std::endl;
    }

    // Emit the recovered struct definitions ahead of the generated trampolines.
    // A function pointer in one may name a struct defined after it.
    for (const auto &sd : structs)
        out << "struct " << sd.name << ";\n";
    for (const auto &sd : structs)
    {
        out << "struct " << sd.name << "\n{\n";
        for (const auto &field : sd.fields)
            out << "    " << field.first << ' ' << field.second << ";\n";
        out << "};\n\n";
    }

    if (casts)
    {
        const std::vector<DeclaredName> names = load_dwarf_names(opts.dwarf_path);
        std::set<std::string> written;
        out << "static const linkpy::py::Type linkpy_program_types[] = {\n";
        const auto write_type = [&](const std::string &name, const std::string &description, const std::string &type) {
            out << std::format("    {{\"{}\", {}, {}, linkpy::py::cast_to<{}>, 0}},\n", name, c_string_literal(description),
                               c_string_literal(type), type);
            written.insert(description);
        };
        for (const CastType &cast : *casts)
            write_type(cast.name, cast.description, cast.type);
        for (const MethodStructType &type : load_dwarf_method_structs(opts.dwarf_path))
        {
            out << std::format("    {{\"\", {}, {}, linkpy::py::methods_of<{}>, {}}},\n", c_string_literal(type.description),
                               c_string_literal(type.type), type.type, type.methods);
            written.insert(type.description);
        }
        for (const DeclaredName &name : names)
            if (!written.contains(name.description))
                write_type("", name.description, name.type);
        out << "    {nullptr, nullptr, nullptr, nullptr, 0}};\nconst linkpy::py::Type *linkpy::py::types() { return linkpy_program_types; }\n\n"
               "static const linkpy::py::ProgramName linkpy_program_names[] = {\n";
        for (const DeclaredName &name : names)
            out << std::format("    {{\"{}\", {{\"{}\", {}, {}, {:d}}}}},\n", name.module, name.name, c_string_literal(name.description),
                               c_string_literal(name.type), name.is_struct);
        out << "    {nullptr, {nullptr, nullptr, nullptr, 0}}};\n"
               "const linkpy::py::ProgramName *linkpy::py::program_names() { return linkpy_program_names; }\n\n";
    }

    // The name the build command compiles the linkstub under (it runs in the
    // work directory), for the #line directives that hand lines back to it.
    const std::string stub_file = std::filesystem::path(outpath).filename().string();
    for (const auto &entry : linkmap)
    {
        gen_code(out, entry, 1 + std::ranges::count(out.view(), '\n'), stub_file, callee_ns(opts.callee));
    }
    // Off: while any function is registered, every call alaska compiled through a
    // pointer out of its module looks its target up. Shims are called by name,
    // where LINKPY_TAKES_HANDLES gives them handles at no cost.
    // out << handle_callees_code(linkmap);

    // Host-language wrappers + registration come last: they call the extern
    // "C" trampolines above by name.
    if (opts.host == Host::Python)
        gen_host_python(out, linkmap);
    else if (opts.host == Host::Lua)
        gen_host_lua(out, linkmap);

    std::ofstream(outpath) << out.view();
    return "";
}

int run_build_command(const std::string &workdir, const std::string &build, bool quiet)
{
    std::string command = "cd '" + workdir + "' && " + build;

    // Quiet: the compiler's chatter goes away, its diagnostics (stderr) stay,
    // because a failed JIT compile must be explainable.
    if (quiet)
        command += " >/dev/null";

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
    // A signal to the host (Alaska's barrier sends SIGUSR2) interrupts the
    // wait, not the build: wait again.
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace linkpy::gen
