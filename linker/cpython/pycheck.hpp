#pragma once
#include <string>
#include <utility>
#include <vector>
#include "linkmap.hpp"

// The auditor's link-time check for a Python callee: does every stub's module
// import, and define the function? It runs in a child process, the configured
// interpreter (LINKPY_PYTHON overrides it), so the auditor carries no Python of
// its own; the process keeps exactly one, the linkstub's, started at the first
// call. The child sees the captured environment minus LD_AUDIT, LD_DEBUG and
// LD_PRELOAD, and the module search path the linkstub's interpreter gets:
// PYTHONPATH, the interpreter's defaults, then `extra_path`. A passing check
// is recorded in the check cache (linkstub_cache.hpp): a start whose record
// still holds runs no interpreter.
namespace linkpy::py {

struct CheckReport
{
    // The child ran to the end and reported on every entry.
    bool complete = false;
    // Each missing function: its index in the link map, and why.
    std::vector<std::pair<std::size_t, std::string>> missing;
    // sys.path as the check searched it.
    std::vector<std::string> search_path;
    // What the interpreter printed on stderr, kept for an incomplete check.
    std::string errors;
};

// Marks the entries found (is_loaded, source_file/source_line).
CheckReport check_functions(std::vector<FunLinkEntry> &linkmap,
                            const std::vector<std::string> &extra_path);

// The interpreter the check runs.
std::string check_interpreter();

} // namespace linkpy::py
