// linkpygen -- the linkstub, built ahead of time. The auditor generates and
// JIT-compiles a linkstub at every start of a program that loads an init
// library; linkpygen does the same once, when the program is built, with the
// same generator (linkgen.hpp), template and build command, and writes the
// result under the stub's name and soname (libinit.so). The program links it
// in place of the stub init library and runs without LD_AUDIT.
//
//   linkpygen --callee python|lua --init <stub libinit.so> --template <file>
//             --build-cmd <cmd> -o <out-dir>/libinit.so
//             [--host c|python|lua --host-template <file>] [--cross-byref]
//             [--init-dir runtime|<dir>] [--check-path <dir>]... [--no-check]
//             [--keep-source <file>]
//
// The linkstub searches for modules the directory it is loaded from, found at
// run time (--init-dir runtime), as it searches the stub library's under the
// auditor; --init-dir <dir> bakes in <dir> instead. --host python|lua adds the
// bindings of that host VM from its --host-template (LINKPY_HOST_LANG and
// HOST_TEMPLATE_PATH under the auditor); --cross-byref lets pointer parameters
// cross to it as proxy handoffs (LINKPY_CROSS_BYREF).
//
// Unless --no-check, the functions are checked first, as the auditor does at
// every start: each stub's module must load and define its function. A Python
// module is searched on PYTHONPATH, the interpreter's defaults, the
// --check-path directories and the directory the linkstub searches (LINKPY_PYTHON names
// another interpreter); a Lua module on src/?.lua;src/?/init.lua;./?.lua (from
// the working directory, as the linkstub's state), the --check-path
// directories, LUA_PATH, Lua's defaults and the directory the linkstub searches. A Lua callee
// needs a build with Lua.
//
// Exit 0 when the library is written, 1 when it could not be generated or
// built, 2 on a usage error (nothing is left at -o then, but for a missing -o).

#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>
#include "dwarfmap.hpp"
#include "linkgen.hpp"
#include "linkstub_cache.hpp"
#include "pycheck.hpp"
#ifdef LINKPYGEN_LUA
#include "luacheck.hpp"
extern "C" {
#include <lualib.h>
}
#endif

namespace fs = std::filesystem;
namespace gen = linkpy::gen;

extern char **environ;

static int usage(const std::string &why)
{
    std::cerr << "linkpygen: " << why << "\n"
              << "usage: linkpygen --callee python|lua --init <stub libinit.so> --template <file>\n"
                 "                 --build-cmd <cmd> -o <out-dir>/libinit.so\n"
                 "                 [--host c|python|lua --host-template <file>] [--cross-byref]\n"
                 "                 [--init-dir runtime|<dir>] [--check-path <dir>]... [--no-check]\n"
                 "                 [--keep-source <file>]\n";
    return 2;
}

// Whichever way a run fails, there is no file at -o.
static void remove_output(const std::string &out)
{
    std::error_code ec;
    if (!out.empty())
        fs::remove(out, ec);
}

// Whether `a` and `b` name one file, or would once created.
static bool same_file(const std::string &a, const std::string &b)
{
    std::error_code ec;
    if (a.empty() || b.empty())
        return false;
    if (fs::equivalent(a, b, ec))
        return true;
    const fs::path pa = fs::weakly_canonical(a, ec);
    return !ec && pa == fs::weakly_canonical(b, ec) && !ec;
}

// Whether `path` is a file that can be read.
static bool readable(const std::string &path)
{
    std::error_code ec;
    return fs::is_regular_file(path, ec) && access(path.c_str(), R_OK) == 0;
}

// A fresh directory under $TMPDIR (or /tmp), "" when none could be made.
static std::string make_workdir()
{
    const char *tmpdir = linkpy_getenv("TMPDIR");
    std::string tmpl = std::string(tmpdir != nullptr && *tmpdir != '\0' ? tmpdir : "/tmp") + "/linkpygen.XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) != nullptr ? buf.data() : "";
}

// `built` copied beside `out` under a temporary name and renamed over it, so
// `out` is either the whole library or absent. "" on success, else the error.
static std::string install(const std::string &built, const std::string &out)
{
    std::string tmp = out + ".XXXXXX";
    std::vector<char> buf(tmp.begin(), tmp.end());
    buf.push_back('\0');
    const int fd = mkstemp(buf.data());
    if (fd < 0)
        return tmp + ": " + strerror(errno);
    close(fd);
    tmp = buf.data();
    std::error_code ec;
    std::string err;
    if (!fs::copy_file(built, tmp, fs::copy_options::overwrite_existing, ec))
        err = tmp + ": " + ec.message();
    else if (fs::permissions(tmp, fs::status(built, ec).permissions(), ec); ec)
        err = tmp + ": " + ec.message();
    else if (rename(tmp.c_str(), out.c_str()) != 0)
        err = out + ": " + strerror(errno);
    if (!err.empty())
        fs::remove(tmp, ec);
    return err;
}

// Generate the linkstub for `linkmap` in `work`, compile it there and install
// it at `out`. The exit status.
static int build(const std::vector<FunLinkEntry> &linkmap, const gen::Options &opts,
                 const std::string &work, const std::string &build_cmd,
                 const std::string &out, const std::string &keep_source)
{
    const std::string source = work + "/linkstub.cpp";
    const std::string failure = gen::generate(linkmap, opts, source);
    if (!failure.empty())
    {
        std::cerr << failure;
        return 1;
    }
    std::error_code ec;
    if (!keep_source.empty() && !fs::copy_file(source, keep_source, fs::copy_options::overwrite_existing, ec))
    {
        std::cerr << "linkpygen: " << keep_source << ": " << ec.message() << "\n";
        return 1;
    }
    // The program's DT_NEEDED and dlopen calls name libinit.so.
    if (gen::run_build_command(work, build_cmd + " -Wl,-soname,libinit.so", /*quiet=*/true) != 0)
    {
        std::cerr << "linkpy: failed to compile the linkstub\n";
        return 1;
    }
    const std::string err = install(work + "/liblinkstub.so", out);
    if (!err.empty())
    {
        std::cerr << "linkpygen: " << err << "\n";
        return 1;
    }
    return 0;
}

// The snapshot the shared code reads its settings from (TMPDIR, the compiler's
// environment, LUA_PATH), as the auditor's does. The check cache is off: a
// build checks afresh. A non-empty `lua_path` (NAME=value) replaces NAME.
static void capture_environment(const std::string &lua_path)
{
    static const char cache_var[] = "LINKPY_CHECK_CACHE=";
    std::vector<std::string> env_strings{std::string(cache_var) + "0"};
    if (!lua_path.empty())
        env_strings.push_back(lua_path);
    const std::size_t lua_name = lua_path.find('=') + 1;
    for (char **e = environ; *e != nullptr; e++)
        if (strncmp(*e, cache_var, sizeof cache_var - 1) != 0
            && (lua_path.empty() || strncmp(*e, lua_path.c_str(), lua_name) != 0))
            env_strings.push_back(*e);
    std::vector<char *> env;
    for (std::string &e : env_strings)
        env.push_back(e.data());
    env.push_back(nullptr);
    linkpy_capture_environment(env.data());
}

int main(int argc, char **argv)
{
    std::string callee, init, tmpl, build_cmd, out, keep_source, init_dir = "runtime";
    std::string host = "c", host_tmpl;
    std::vector<std::string> check_path;
    bool no_check = false, cross_byref = false;
    // A usage error removes the library at -o too, wherever -o stands.
    for (int i = 1; i + 1 < argc; i++)
        if (std::string(argv[i]) == "-o")
            out = argv[i + 1];
    // -o that is the --init library is its input: never removed.
    std::string init_arg;
    for (int i = 1; i + 1 < argc; i++)
        if (std::string(argv[i]) == "--init")
            init_arg = argv[i + 1];
    const auto bail = [&](int status) {
        if (!same_file(init_arg, out))
            remove_output(out);
        return status;
    };
    for (int i = 1; i < argc; i++)
    {
        const std::string arg = argv[i];
        if (arg == "--no-check")
        {
            no_check = true;
            continue;
        }
        if (arg == "--cross-byref")
        {
            cross_byref = true;
            continue;
        }
        if (arg == "--check-path")
        {
            if (++i == argc)
                return bail(usage(arg + " needs a value"));
            check_path.push_back(argv[i]);
            continue;
        }
        std::string *val = arg == "--callee"        ? &callee
                         : arg == "--init"          ? &init
                         : arg == "--template"      ? &tmpl
                         : arg == "--build-cmd"     ? &build_cmd
                         : arg == "-o"              ? &out
                         : arg == "--keep-source"   ? &keep_source
                         : arg == "--init-dir"      ? &init_dir
                         : arg == "--host"          ? &host
                         : arg == "--host-template" ? &host_tmpl
                                                    : nullptr;
        if (val == nullptr)
            return bail(usage("unknown option " + arg));
        if (++i == argc)
            return bail(usage(arg + " needs a value"));
        *val = argv[i];
    }
    if (callee != "python" && callee != "lua")
        return bail(usage("--callee must be python or lua"));
#ifndef LINKPYGEN_LUA
    if (callee == "lua")
    {
        std::cerr << "linkpygen: built without Lua\n";
        return bail(2);
    }
#endif
    if (init.empty() || tmpl.empty() || build_cmd.empty() || out.empty())
        return bail(usage("--init, --template, --build-cmd and -o are required"));
    if (host != "c" && host != "python" && host != "lua")
        return bail(usage("--host must be c, python or lua"));
    if (host != "c" && host_tmpl.empty())
        return bail(usage("--host " + host + " needs --host-template"));
    if (same_file(init, out))
        return usage("-o " + out + " is the --init library " + init + ": it would replace its own input");
    const gen::Callee lang = callee == "lua" ? gen::Callee::Lua : gen::Callee::Python;

    std::string lua_path;
#ifdef LINKPYGEN_LUA
    // The Lua check searches the --check-path directories first, put before
    // the path it reads: LUA_PATH_5_x if set, else LUA_PATH (set_search_path
    // in lua/luacpputils.cpp).
    if (lang == gen::Callee::Lua && !check_path.empty())
    {
        std::string var = std::string("LUA_PATH") + LUA_VERSUFFIX;
        const char *now = getenv(var.c_str());
        if (now == nullptr)
            now = getenv((var = "LUA_PATH").c_str());
        lua_path = var + "=";
        for (const std::string &d : check_path)
            lua_path += d + "/?.lua;" + d + "/?/init.lua;";
        lua_path += now != nullptr ? now : ";;";
    }
#endif
    capture_environment(lua_path);

    // A library already at -o goes first: after a failure there is none.
    remove_output(out);
    std::error_code ec;

    for (const auto &[what, path] : {std::pair<const char *, const std::string &>{"the stub library", init},
                                     {"the template", tmpl}, {"the host template", host != "c" ? host_tmpl : tmpl}})
        if (!readable(path))
        {
            std::cerr << "linkpy: ERROR: cannot read " << what << " " << path << "\n";
            return 1;
        }

    std::vector<FunLinkEntry> linkmap = gen::load_linkmap(init);
    if (linkmap.empty() && !load_dwarf_casts(init))
    {
        std::cerr << "linkpy: ERROR: no stub functions in the DWARF of " << init << "\n";
        return 1;
    }

    // The output's directory, absolute even for a bare file name.
    const std::string out_dir = fs::absolute(out, ec).parent_path().lexically_normal().string();
    // Where the linkstub looks for modules at run time, so where the check does.
    const std::string init_dir_path = init_dir == "runtime" ? out_dir : fs::absolute(init_dir, ec).lexically_normal().string();
    if (!no_check && !linkmap.empty())
    {
        linkpy::check::CheckReport report;
        std::string hint = "--no-check skips the check";
#ifdef LINKPYGEN_LUA
        if (lang == gen::Callee::Lua)
            report = linkpy::lua::check_functions(linkmap, init_dir_path);
        else
#endif
        {
            check_path.push_back(init_dir_path);
            report = linkpy::py::check_functions(linkmap, check_path);
            hint = "interpreter " + linkpy::py::check_interpreter() + "; LINKPY_PYTHON names another, " + hint;
        }
        const std::string failure = gen::check_failure(report, linkmap, lang, hint);
        if (!failure.empty())
        {
            std::cerr << failure;
            return 1;
        }
    }

    gen::Options opts{.callee = lang};
    opts.host = host == "python" ? gen::Host::Python : host == "lua" ? gen::Host::Lua : gen::Host::C;
    opts.host_template_path = host_tmpl;
    opts.cross_byref = cross_byref;
    opts.dwarf_path = init;
    opts.template_path = tmpl;
    // Runtime: the build-time directory is what the linkstub falls back to.
    opts.init_dir_path = init_dir_path;
    opts.init_dir = init_dir == "runtime" ? gen::InitDir::Runtime : gen::InitDir::Fixed;

    const std::string work = make_workdir();
    if (work.empty())
    {
        std::cerr << "linkpygen: cannot create a work directory: " << strerror(errno) << "\n";
        return 1;
    }
    const int status = build(linkmap, opts, work, build_cmd, out, keep_source);
    fs::remove_all(work, ec);
    return status;
}
