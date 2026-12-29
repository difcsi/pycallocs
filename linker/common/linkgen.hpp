#pragma once
#include <string>
#include <vector>
#include "linkmap.hpp"
#include "linkcheck.hpp"

// The linkstub generator, shared by the auditors (audit.so, audit_lua.so) and
// the build-time tool: the link map from the stub library's DWARF, the printed
// C++ source of the linkstub, the text of a failed link-time check and the
// build command's fork/exec. Nothing here throws, and errors come back as
// values: the auditors call it from la_objsearch, where an exception thrown
// during a start-up load aborts the process (glibc bug 30515).
namespace linkpy::gen {

// The language of the callee VM the linkstub embeds, and of the host that calls
// the foreign functions (C: plain extern "C" surface).
enum class Callee { Python, Lua };
enum class Host { C, Python, Lua };
// How the stub library's directory reaches the linkstub's module search path:
// not at all, a fixed path (Options::init_dir_path), or found at run time.
enum class InitDir { None, Fixed, Runtime };

const char *lang_name(Callee);     // "Python" / "Lua"
const char *callee_ns(Callee);     // namespace qualifier of the marshaller
const char *callee_marker(Callee); // FunLinkEntry::lang value: "py" / "lua"

struct Options
{
    Callee callee;
    Host host = Host::C;
    // Pointer params cross to a host VM as proxy handoffs instead of rejecting.
    bool cross_byref = false;
    std::string dwarf_path;         // the stub library (struct definitions)
    std::string template_path;
    std::string host_template_path; // needed when host != C
    InitDir init_dir = InitDir::Fixed;
    std::string init_dir_path;      // the Fixed directory, the Runtime fallback
};

// The link map in the DWARF of `dwarf_path`; empty when the file is missing.
std::vector<FunLinkEntry> load_linkmap(const std::string &dwarf_path);
// The absolute directory holding `dwarf_path`, "" on error.
std::string init_lib_dir(const std::string &dwarf_path);

// The checks generate() starts with: mixed-language entries, a same-language
// host, signatures and types for linkpy_cast that cannot cross. "" when all pass, else
// the diagnostic lines, each ending in a newline.
std::string validate(const std::vector<FunLinkEntry> &linkmap, const Options &opts);
// Write the linkstub source to `outpath`. "" on success, else the diagnostics
// (see validate; also a missing host template).
std::string generate(const std::vector<FunLinkEntry> &linkmap, const Options &opts,
                     const std::string &outpath);

// The text for a link-time check that did not pass, "" when it did. `hint`
// says where to look when the check could not finish; `refusal` opens the
// closing line (a uniqtype library is refused at its bind or its call).
std::string check_failure(const check::CheckReport &report, const std::vector<FunLinkEntry> &linkmap,
                          Callee callee, const std::string &hint,
                          const std::string &refusal = "refusing to load libinit.so");

// Run `command` with /bin/sh in `workdir`, without LD_AUDIT, LD_DEBUG and
// LD_PRELOAD; `quiet` drops its stdout. The exit status, -1 when it could not
// be run.
int run_build_command(const std::string &workdir, const std::string &command, bool quiet);

} // namespace linkpy::gen
