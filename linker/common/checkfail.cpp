#include <sstream>
#include "linkgen.hpp"

// Apart from linkgen.cpp, so the uniqtype runtimes link the check's text
// without libdw.

namespace linkpy::gen {

const char *lang_name(Callee c) { return c == Callee::Lua ? "Lua" : "Python"; }

std::string check_failure(const check::CheckReport &report, const std::vector<FunLinkEntry> &linkmap,
                          Callee callee, const std::string &hint, const std::string &refusal)
{
    std::ostringstream err;
    if (!report.complete)
    {
        err << report.errors;
        err << "linkpy: ERROR: " << refusal << ": the check of its " << lang_name(callee)
            << " functions did not finish (" << hint << ")" << std::endl;
        return err.str();
    }
    if (report.missing.empty())
        return "";
    for (const auto &[index, why] : report.missing)
    {
        const FunLinkEntry &entry = linkmap[index];
        err << "linkpy: ERROR: " << entry.module_name << "." << entry.name;
        if (!entry.decl_file.empty())
            err << " (stub " << entry.decl_file << ":" << entry.decl_line << ")";
        err << ": " << why << std::endl;
    }
    err << "linkpy: module search path:";
    for (const auto &dir : report.search_path)
        err << " " << dir;
    err << std::endl;
    err << "linkpy: ERROR: " << refusal << ": " << report.missing.size() << " of "
        << linkmap.size() << " " << lang_name(callee) << " function(s) missing" << std::endl;
    return err.str();
}

} // namespace linkpy::gen
