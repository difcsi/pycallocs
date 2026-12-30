#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>
#include "linkmap.hpp"
#include "stubgen.hpp"
// #define DEBUG

namespace fs = std::filesystem;

void print_help()
{
    std::cout << "Usage: pystubgen [--uniqtype] [include_path] [gen_path]" << std::endl;
    std::cout << "  include_path: Path to the directory containing .py.h files (default: ./include/)" << std::endl;
    std::cout << "  gen_path: Path to the directory where generated files will be saved (default: ./gen/)" << std::endl;
    std::cout << "  --uniqtype: write the uniqtype mode's stubs: each <mod>.<lang>.c defines its" << std::endl;
    std::cout << "    functions as jumps through slots, and <gen_path>/linkpy_uq_init.c holds the" << std::endl;
    std::cout << "    slots and hands them to the callee runtime (linkpy_uq_bind) at load. Build" << std::endl;
    std::cout << "    them with allocscc, so that liballocs knows each function's type." << std::endl;
    std::cout << "  -h, --help: Show this help message and exit" << std::endl;
    std::cout << std::endl;
    std::cout << "Always writes <gen_path>/heap_hints.txt: the functions whose pointer arguments" << std::endl;
    std::cout << "escape into Python (one name per line), for Yukon's heap-promotion pass." << std::endl;
}

int main(int argc, char *argv[])
{

    std::string includePath = "./include/";
    std::string genPath = "./gen/";

    // Positional args (include_path, gen_path).
    std::vector<std::string> positionals;
    bool uniqtype = false;
    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help")
        {
            print_help();
            return 0;
        }
        else if (arg == "--uniqtype")
        {
            uniqtype = true;
        }
        else
        {
            positionals.push_back(arg);
        }
    }
    if (positionals.size() > 0)
        includePath = positionals[0];
    if (positionals.size() > 1)
        genPath = positionals[1];

    try
    {
        if (!fs::exists(includePath) || !fs::is_directory(includePath))
        {
#ifdef DEBUG
            std::cerr << "Error: " << includePath << " does not exist or is not a directory." << std::endl;
#endif
            return 1;
        }
        // Functions whose pointer arguments escape into Python; collected across
        // all modules and de-duplicated. Written to heap_hints.txt below.
        std::set<std::string> heap_hints;
        // Uniqtype mode: every module's functions, in slot order, and its headers.
        std::vector<FunLinkEntry> uq_fns;
        std::vector<std::string> uq_headers;
        for (const auto &entry : fs::recursive_directory_iterator(includePath))
        {
            if (entry.is_regular_file())
            {
                std::string filename = entry.path().filename().string();
                std::string module = stub_module_name(filename);
                if (!module.empty())
                {
                    const std::string content = header_text(entry.path().string());
                    auto modlmap = gen_lmap(module, extractSignatures(content));
                    // Strip the trailing ".h" and append ".c": <mod>.py.h -> <mod>.py.c,
                    // <mod>.lua.h -> <mod>.lua.c.
                    const std::string out = genPath + filename.substr(0, filename.size() - 2) + ".c";
                    if (uniqtype)
                    {
                        gen_uq_stubs(out, filename, modlmap, uq_fns.size());
                        uq_fns.insert(uq_fns.end(), modlmap.begin(), modlmap.end());
                        uq_headers.push_back(filename);
                    }
                    else
                        gen_stubs(out, filename, modlmap, function_types(content), declarations(content).typed);
                    auto escaping = escaping_functions(modlmap);
                    heap_hints.insert(escaping.begin(), escaping.end());

#ifdef DEBUG

                    std::cout << "=== " << filename << " ===" << std::endl;
                    if (signatures.empty())
                    {
                        std::cout << "No function signatures found." << std::endl;
                    }
                    else
                    {
                        for (const auto &sig : signatures)
                        {
                            std::cout << sig << std::endl;
                        }
                    }
                    std::cout << std::endl;
#endif
                }
            }
        }

        if (uniqtype)
            gen_uq_init(genPath + "linkpy_uq_init.c", uq_headers, uq_fns);

        // Yukon heap-promotion hints: the functions whose pointer arguments
        // escape into Python (so an address-taken stack object flowing into one
        // of them must be promoted to the heap). Always emitted.
        std::ofstream hints(genPath + "heap_hints.txt");
        write_heap_hints(hints, heap_hints);
    }
    catch (const std::exception &e)
    {
#ifdef DEBUG
        std::cerr << "Error: " << e.what() << std::endl;
#endif
        return 1;
    }

    return 0;
}