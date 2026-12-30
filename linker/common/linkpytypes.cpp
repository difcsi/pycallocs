// linkpytypes -- the types of the names in a Python module, for dlsym.
//
//   linkpytypes [-I <dir>]... <module>.py.h|<module>.py -o <module>.py-types.so [--print]
//
// The header declares names of the module, `extern <typedef> <name>;` or
// `extern <type> <name>(<parameters>);`. As for a stub library, C is generated from it,
// compiled ($CC, else cc) and its DWARF read. What dlsym needs of that goes into the
// library as a table (linkpy_types.h). --print also writes it to stdout, a line of name
// and description for each.
//
// For a module without a header beside it, cpython/pyhgen.py makes one of the type hints,
// which --print shows first. Names whose hints give no type are left out with a message.
//
// Exit 0 when the library is written, 1 when the header is refused or does not compile,
// 2 on a usage error. After a failure there is nothing at -o.

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>
#include "dwarfmap.hpp"
#include "linkgen.hpp"
#include "linkstub_cache.hpp"
#include "stubgen.hpp"
#include "toolfile.hpp"

namespace fs = std::filesystem;

extern char **environ;

static int usage(const std::string &why)
{
    std::cerr << "linkpytypes: " << why << "\n"
              << "usage: linkpytypes [-I <dir>]... <module>.py.h|<module>.py -o <file> [--print]\n";
    return 2;
}

static int failed(const std::string &why)
{
    std::cerr << "linkpytypes: " << why << "\n";
    return 1;
}

static std::string quoted(const std::string &argument)
{
    std::string text = "'";
    for (char c : argument)
        text += c == '\'' ? "'\\''" : std::string(1, c);
    return text + "'";
}

static std::string c_string(const std::string &s)
{
    std::string text = "\"";
    for (char c : s)
        text += (c == '"' || c == '\\' ? "\\" : "") + std::string(1, c);
    return text + "\"";
}

static bool write(const std::string &path, const std::string &text)
{
    std::ofstream out(path);
    out << text;
    return bool(out.flush());
}

// What the file `header` itself has in the preprocessed `path`.
static std::string own_text(const std::string &path, const std::string &header)
{
    std::ifstream in(path);
    std::string text;
    bool own = false;
    for (std::string line; std::getline(in, line);)
        if (line.starts_with("# "))
            own = line.contains(" " + c_string(header));
        else if (own && !line.starts_with("#"))
            text += line + "\n";
    return text;
}

// The header `out` from the hints in `module`. False if it cannot be read, which is reported.
static bool from_hints(const std::string &module, const std::vector<std::string> &include_dirs, const std::string &out)
{
    const char *python = linkpy_getenv("LINKPY_PYTHON");
    std::string command = quoted(python != nullptr && *python != '\0' ? python : LINKPY_PYTHON_EXE) + " -I "
        + quoted(LINKPY_PYHGEN) + " --module " + quoted(module) + " --out " + quoted(out);
    for (const std::string &dir : include_dirs)
        command += " -I " + quoted(dir);
    return linkpy::gen::run_build_command(".", command, false) == 0; // as PYTHONPATH may be relative
}

// `module` is what the header is of, or empty for one written by hand.
static int make(const std::string &header, const std::string &module, const std::vector<std::string> &include_dirs,
                const std::string &work, const std::string &out, bool print)
{
    const std::string &given = module.empty() ? header : module;
    const std::string prefix = "linkpytypes: " + (module.empty() ? "" : fs::path(module).filename().string() + ": ");
    const std::string source = fs::path(header).stem().string() + ".c";
    std::string code = "#include " + c_string(header) + "\n";
    const char *cc = linkpy_getenv("CC");
    const std::string compiler = std::string(cc != nullptr && *cc != '\0' ? cc : "cc") + [&] {
        std::string flags;
        for (const std::string &dir : include_dirs)
            flags += " -I " + quoted(dir);
        return flags;
    }();
    const std::string compile = compiler + " -g -fPIC -shared";
    if (!write(work + "/" + source, code))
        return failed("cannot write to " + work);
    if (linkpy::gen::run_build_command(work, compiler + " -E -o header.i " + quoted(source), false) != 0)
        return failed(given + " does not compile");
    const Declarations declared = declarations(own_text(work + "/header.i", header));
    for (const std::string &text : declared.unread)
        std::cerr << "linkpytypes: cannot read the declaration '" << text << "'\n";
    if (!declared.unread.empty())
        return 1;
    for (const Declaration &one : declared.names)
        code += kept_name(one.name);
    if (!write(work + "/" + source, code))
        return failed("cannot write to " + work);
    if (linkpy::gen::run_build_command(work, compile + " -o types.so " + quoted(source), false) != 0)
        return failed(given + " does not compile");

    std::vector<DeclaredName> names = load_dwarf_names(work + "/types.so");
    bool refused = false;
    std::string table;
    if (!module.empty())
    {
        for (const Declaration &one : declared.names)
            if (std::ranges::find(names, one.name, &DeclaredName::name) == names.end())
                std::cerr << prefix << one.name << ": is neither a function nor a struct of functions\n";
        std::erase_if(names, [&](const DeclaredName &name) {
            if (!name.refusal.empty())
                std::cerr << prefix << name.name << ": " << name.refusal << "\n";
            return !name.refusal.empty();
        });
    }
    for (const DeclaredName &name : names)
    {
        if (!name.refusal.empty())
            std::cerr << prefix << name.name << ": " << name.refusal << "\n";
        refused |= !name.refusal.empty();
        table += "    {" + c_string(name.name) + ", " + c_string(name.description) + ", " + c_string(name.type)
            + (name.is_struct ? ", 1},\n" : ", 0},\n");
    }
    if (refused)
        return 1;
    if (names.empty())
        return failed(given + " declares nothing");

    if (!write(work + "/table.c", "#include " + c_string(LINKPY_COMMON_DIR "/linkpy_types.h")
                   + "\nstatic const struct linkpy_declared names[] = {\n" + table
                   + "    {0, 0, 0, 0}};\nconst struct linkpy_types linkpy_types = {LINKPY_TYPES_VERSION, names};\n"))
        return failed("cannot write to " + work);
    if (linkpy::gen::run_build_command(work, compile + " -o types.so " + quoted(source) + " table.c", false) != 0)
        return failed("cannot compile the table of " + given);
    if (const std::string why = install(work + "/types.so", out); !why.empty())
        return failed(why);
    if (print && !module.empty())
        std::cout << std::ifstream(header).rdbuf() << "\n";
    if (print)
        for (const DeclaredName &name : names)
            std::cout << name.name << "\t" << name.description << "\n";
    return 0;
}

int main(int argc, char **argv)
{
    std::string header, out;
    std::vector<std::string> include_dirs;
    bool print = false;
    std::error_code ec;
    for (int i = 1; i < argc; i++)
    {
        const std::string arg = argv[i];
        if (arg == "--print")
            print = true;
        else if (arg == "-o" || arg == "-I")
        {
            if (++i == argc)
                return usage(arg + " needs a value");
            if (arg == "-o")
                out = argv[i];
            else
                include_dirs.push_back(fs::absolute(argv[i], ec).string());
        }
        else if (arg.starts_with("-I"))
            include_dirs.push_back(fs::absolute(arg.substr(2), ec).string());
        else if (arg.starts_with("-") || !header.empty())
            return usage("unknown argument " + arg);
        else
            header = arg;
    }
    std::string module;
    if (header.ends_with(".py"))
    {
        module = std::exchange(header, header + ".h");
        if (fs::is_regular_file(header, ec))
            module.clear();
    }
    if (out.empty() || !header.ends_with(".py.h"))
        return usage("a module's file <module>.py or its header <module>.py.h, and -o are required");
    if (same_file(header, out) || (!module.empty() && same_file(module, out)))
        return usage("-o is the header or the module");
    if (const std::string &given = module.empty() ? header : module; !fs::is_regular_file(given, ec))
    {
        fs::remove(out, ec);
        return failed("cannot read " + given);
    }
    header = fs::absolute(header, ec).string();
    include_dirs.insert(include_dirs.begin(), fs::path(header).parent_path().string());

    linkpy_capture_environment(environ);
    const std::string work = make_workdir("linkpytypes");
    if (work.empty())
    {
        const std::string why = strerror(errno);
        fs::remove(out, ec);
        return failed("cannot create a work directory: " + why);
    }
    int status = 1;
    if (!module.empty())
    {
        module = fs::absolute(module, ec).string();
        header = fs::absolute(work, ec).string() + "/" + fs::path(header).filename().string();
    }
    if (module.empty() || from_hints(module, include_dirs, header))
        status = make(header, module, include_dirs, work, out, print);
    fs::remove_all(work, ec);
    if (status != 0)
        fs::remove(out, ec);
    return status;
}
