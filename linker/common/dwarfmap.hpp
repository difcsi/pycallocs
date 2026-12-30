#pragma once
#include <optional>
#include <string>
#include <vector>
#include <utility>
#include "linkmap.hpp"

std::vector<FunLinkEntry> load_dwarf_map(const std::string &path);

// A function typedef of a stub header, for linkpy_cast.
struct CastType
{
    std::string name;
    std::string type;     // a pointer to it in C++, "struct reply (*)(struct request)"
    std::string refusal;  // why linkpy_cast cannot make one, "" if it can
    std::string description; // equal for two types exactly if they are the same to C and to LinkPy
};

// A name that a header declares for dlsym: a function, by a typedef or in a type library
// by its prototype too, or a struct.
struct DeclaredName
{
    std::string module, name, type, refusal, description;
    bool is_struct = false;
};
std::vector<DeclaredName> load_dwarf_names(const std::string &path);

// The structs of methods that the declared names are and that functions of the declared types and
// of the typedefs for linkpy_cast return, each once.
struct MethodStructType
{
    std::string type, description;
    std::size_t methods;
};
std::vector<MethodStructType> load_dwarf_method_structs(const std::string &path);

// The typedefs in `path`; nullopt if no stub header includes linkpy_dlfcn.h.
std::optional<std::vector<CastType>> load_dwarf_casts(const std::string &path);

// A C struct definition recovered from DWARF: its tag name and ordered fields
// as (type-spelling, field-name) pairs, e.g. {"Point", {{"int","x"},{"int","y"}}}.
struct StructDef
{
    std::string name;
    std::vector<std::pair<std::string, std::string>> fields;
};

// The struct types passed/returned by value across the stub functions and the
// typedefs for linkpy_cast in `path`,
// in definition order (a struct used as another's field comes first). The auditor
// emits these into the linkstub so the generated trampolines can name the types.
std::vector<StructDef> load_dwarf_structs(const std::string &path);
