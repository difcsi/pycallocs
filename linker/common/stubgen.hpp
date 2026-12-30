#pragma once
#include <string>
#include <vector>
#include "linkmap.hpp"

// Stub headers (<mod>.py.h, <mod>.lua.h) read, and the C of a stub library written.

std::string stub_module_name(const std::string &filename);
std::string header_text(const std::string &filepath);
std::vector<std::string> extractSignatures(const std::string &content);
std::vector<std::string> function_types(const std::string &content);

// The names that a header declares for dlsym, by the form of the declaration.
struct Declarations
{
    std::vector<std::string> typed;       // extern <typedef or struct> <name>;
    std::vector<std::string> prototypes;  // extern <type> <name>(<parameters>);
    std::vector<std::string> unread;      // any other, as it stands there
};
Declarations declarations(const std::string &content);
// A variable that keeps the type of the declared `name` in the DWARF.
std::string kept_name(const std::string &name);

std::vector<FunLinkEntry> gen_lmap(const std::string &module, const std::vector<std::string> &signatures);

void gen_stubs(const std::string &filepath, const std::string &header, std::vector<FunLinkEntry> &signatures,
               const std::vector<std::string> &types, const std::vector<std::string> &typed);
void gen_uq_stubs(const std::string &filepath, const std::string &header,
                  const std::vector<FunLinkEntry> &signatures, std::size_t first);
void gen_uq_init(const std::string &filepath, const std::vector<std::string> &headers,
                 const std::vector<FunLinkEntry> &fns);
