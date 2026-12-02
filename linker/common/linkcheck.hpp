#pragma once
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include "linkmap.hpp"

// What the auditor's link-time check found, for either callee language (a
// Python callee is checked in a child process, cpython/pycheck.cpp; a Lua one
// in the auditor, lua/luacheck.cpp), and the record a passing check leaves in
// the check cache (linkstub_cache.hpp). Nothing here throws: the check runs
// from la_objsearch, where an exception thrown during a start-up load aborts
// the process (glibc bug 30515) however close by it is caught.
namespace linkpy::check {

struct CheckReport
{
    // The check ran to the end and reported on every entry.
    bool complete = false;
    // Each missing function: its index in the link map, and why.
    std::vector<std::pair<std::size_t, std::string>> missing;
    // The module search path as the check searched it.
    std::vector<std::string> search_path;
    // What the check printed on its way, kept for an incomplete check.
    std::string errors;
};

// A record is a header line, then one tab-separated line per item:
//   ok <tab> <file> <tab> <first line>     one per link-map entry, in order
//                                          (file "" when not on disk)
//   file <tab> <path> <tab> <size> <tab> <mtime_ns>
//   dir <tab> <path> <tab> <mtime_ns>      (-1: not there)
constexpr const char *RECORD_HEADER = "linkpy-check-1";

// `line` split at tabs.
std::vector<std::string> fields(const std::string &line);
// `text` as lines, each split at tabs; a last line without its newline (a
// check that died writing it) is dropped.
std::vector<std::vector<std::string>> records(const std::string &text);
bool parse_int(const std::string &s, long long &value);
long long mtime_ns(const struct stat &st);
// An `ok` line: fun is found, defined where it says.
void mark_found(FunLinkEntry &fun, const std::vector<std::string> &f);
// A recorded check that still holds: every file it loaded and directory it
// searched stats as recorded. Marks the entries found, as the check did.
bool replay(const std::string &record, std::vector<FunLinkEntry> &linkmap);

} // namespace linkpy::check
