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
};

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
