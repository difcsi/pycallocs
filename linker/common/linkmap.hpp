#pragma once
#include <string>
#include <vector>
#include <set>
#include <iosfwd>
struct FunLinkEntry
{
    std::string module_name;
    std::string return_type;
    std::string name;
    std::vector<std::pair<std::string, std::string>> params;

    // Callee language of the stub this entry came from: "py", "lua", or ""
    // (unknown, e.g. an entry parsed from the colon form). Populated by the
    // DWARF path from the decl-file marker (.py. / .lua.). In-memory only; it
    // does not ride along in to_string()'s interchange format.
    std::string lang;

    // Where the callee is defined: the absolute path of its .py/.lua file and
    // the line its definition starts on, filled by the auditor's verify step
    // when the interpreter knows them (empty / 0 otherwise). The linkstub's
    // DEBUG build points its run_function call there with #line. In-memory
    // only, like lang.
    std::string source_file;
    int source_line = 0;

    // The stub's own definition (DW_AT_decl_file/decl_line of the DWARF
    // entry), for diagnostics about it; empty / 0 when the DWARF has none.
    // In-memory only.
    std::string decl_file;
    int decl_line = 0;

    // From the DWARF, in-memory only: why the signature cannot be linked ("" if it
    // can), whether it returns a tagged struct (an enum and a union, filled from
    // the Python value's type) and whether that has a function pointer arm.
    std::string refusal;
    bool returns_tagged = false;
    bool returns_closure = false;
    // The first parameter only Python takes from C (text, lists, functions, ...),
    // for messages, "" if there is none; and whether C functions are among them.
    std::string new_value;
    bool takes_functions = false;

    bool is_loaded;
    FunLinkEntry(const std::string &module, const std::string &name, const std::string &return_type,
                 const std::vector<std::pair<std::string, std::string>> &params)
        : module_name(module), return_type(return_type), name(name), params(params), is_loaded(false) {}
    // Parse an entry from the colon-delimited form (module:name:ret:type:name:...).
    // Nothing in-tree reads an .lmap file any more (DWARF is the sole source of
    // types), but this round-trips with to_string() so an entry can still be
    // passed around as a string if ever needed.
    FunLinkEntry(const std::string &line);
    // Serialise an entry to that same colon-delimited form. Used as the in-memory
    // interchange the linkpychk runner pipes into tools/pytypecheck.py (--lmap -).
    std::string to_string() const;
    std::vector<std::string> get_funcvec();
    // "int a, int b" — the parameter list as a C declaration.
    std::string params_decl() const;
    // "a, b" — just the parameter names, for forwarding to a call.
    std::string params_args() const;
    // True if any parameter is a pointer that ESCAPES into Python, i.e. one the
    // trampoline wraps in a pycallocs proxy (passed by reference). This mirrors
    // arg_to_PyObject in pycpputils.hpp: char*/const char* become a by-value
    // Python str (the C pointer does not escape) and are excluded; any other
    // pointer is included. Used to emit Yukon's heap-promotion hints.
    bool has_escaping_pointer() const;
    friend std::istream &operator>>(std::istream &is, FunLinkEntry &e);
    friend std::ostream &operator<<(std::ostream &os, const FunLinkEntry &e);
};

// Generated code (C or C++) that registers the functions with a pointer parameter
// while the library holding them is loaded, so that C alaska compiled passes them
// handles through a function pointer too. "" if there are none.
std::string handle_callees_code(const std::vector<FunLinkEntry> &fns);

const FunLinkEntry* find_function(const std::vector<FunLinkEntry> &linkmap, const std::string &name);

// True if the single (type, name) parameter is a pointer that escapes into the
// VM (i.e. anything but a single-level char* string). The per-parameter form
// of has_escaping_pointer(), shared with the host-binding codegen.
bool param_escapes(const std::pair<std::string, std::string> &p);

// Cross-language (VM-host) guard: a signature may cross a VM->VM boundary if
// every value crosses by value -- a single-level char* parameter crosses as a
// string -- or, when allow_byref_params is set (LINKPY_CROSS_BYREF), if its
// pointer parameters cross as proxy handoffs. A pointer return -- char*
// included -- is always rejected: no by-value C lifetime to hand over. Returns
// "" when the entry may cross, else a reason naming the offending part.
std::string cross_reject_reason(const FunLinkEntry &e, bool allow_byref_params);

// Yukon heap-promotion hints. escaping_functions() returns the names of the
// entries whose pointer arguments escape into Python (sorted, de-duplicated);
// write_heap_hints() writes the hints file (header comment + one name per line).
// Shared by pystubgen (header-derived) and the standalone heaphints tool
// (DWARF-derived) so both emit byte-identical files.
std::set<std::string> escaping_functions(const std::vector<FunLinkEntry> &entries);
void write_heap_hints(std::ostream &os, const std::set<std::string> &names);