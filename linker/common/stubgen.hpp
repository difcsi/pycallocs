#pragma once
#include <string>
#include <vector>
#include "linkmap.hpp"

// Stub headers (<mod>.py.h, <mod>.lua.h) read, and the C of a stub library written.

std::string stub_module_name(const std::string &filename);
std::string header_text(const std::string &filepath);
std::vector<std::string> extractSignatures(const std::string &content);
std::vector<std::string> function_types(const std::string &content);

// The names that a stub header declares for dlsym: extern <type> <name>;
std::vector<std::string> typed_names(const std::string &content);

// The names that preprocessed C declares, functions and data.
struct Declaration
{
    std::string name;
    bool is_extern, is_prototype;
};
struct Declarations
{
    std::vector<Declaration> names;
    std::vector<std::string> unread;      // declarations not understood
};
Declarations declarations(const std::string &preprocessed);
// A variable that keeps the type of the declared `name` in the DWARF.
std::string kept_name(const std::string &name);

std::vector<FunLinkEntry> gen_lmap(const std::string &module, const std::vector<std::string> &signatures);

void gen_stubs(const std::string &filepath, const std::string &header, std::vector<FunLinkEntry> &signatures,
               const std::vector<std::string> &types, const std::vector<std::string> &typed);
void gen_uq_stubs(const std::string &filepath, const std::string &header,
                  const std::vector<FunLinkEntry> &signatures, std::size_t first);
void gen_uq_init(const std::string &filepath, const std::vector<std::string> &headers,
                 const std::vector<FunLinkEntry> &fns);
