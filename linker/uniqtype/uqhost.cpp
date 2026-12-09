#include "uqhost.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>

namespace linkpy::uq::host {

namespace {

bool lookup(void *h, Abi &abi, const char *&missing)
{
    std::pair<const char *, void **> syms[] = {
        {"linkpy_uq_functions_copy", reinterpret_cast<void **>(&abi.functions_copy)},
        {"linkpy_uq_host_enter", reinterpret_cast<void **>(&abi.host_enter)},
        {"linkpy_uq_host_leave", reinterpret_cast<void **>(&abi.host_leave)},
        {"linkpy_uq_take_error", reinterpret_cast<void **>(&abi.take_error)},
        {"linkpy_uq_bind_pending_for", reinterpret_cast<void **>(&abi.bind_pending_for)},
    };
    for (auto &[name, out] : syms)
        if (!(*out = dlsym(h, name)))
        {
            missing = name;
            return false;
        }
    return true;
}

// The library's own functions: the registry has every bound library's.
std::vector<Function *> functions_of(void *h, const Abi &abi)
{
    link_map *lm = nullptr;
    std::vector<Function *> fs;
    if (dlinfo(h, RTLD_DI_LINKMAP, &lm) != 0)
        return fs;
    // A snapshot: another thread's dlopen may grow the registry meanwhile.
    std::vector<Function *> all;
    for (std::size_t n; (n = abi.functions_copy(all.data(), all.size())) > all.size();)
        all.resize(n);
    for (Function *f : all)
    {
        Dl_info info;
        link_map *in = nullptr;
        if (dladdr1(f->fn, &info, reinterpret_cast<void **>(&in), RTLD_DL_LINKMAP) && in == lm)
            fs.push_back(f);
    }
    return fs;
}

bool cross_byref()
{
    const char *env = std::getenv("LINKPY_CROSS_BYREF");
    return env && *env && std::strcmp(env, "0") != 0;
}

} // namespace

Opened open(const char *path, const char *lang, const char *Lang, Abi &abi, Modules &mods,
            std::string &text)
{
    void *h = dlopen(path, RTLD_NOW);
    if (!h)
    {
        text = std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror();
        return Opened::Refused;
    }
    if (!dlsym(h, "linkpy_uniqtype_mode"))
        return Opened::NotUniqtype;
    // Before the bind, which in a runtime of the host's language could
    // already start a second interpreter: as the auditor refuses a
    // same-language linkstub.
    auto *callee = reinterpret_cast<const char *(*)()>(dlsym(h, "linkpy_uq_callee_lang"));
    if (!callee)
    {
        text = std::string("linkpy: ERROR: ") + path
               + " has no linkpy_uq_callee_lang; not a uniqtype-mode stub library";
        return Opened::Refused;
    }
    if (std::strcmp(callee(), lang) == 0)
    {
        const std::string same = std::string("the host language matches the callee language (") + lang + ")";
        // Nor may a call from C into it start that interpreter.
        if (auto *refuse = reinterpret_cast<void (*)(void *, const char *)>(dlsym(h, "linkpy_uq_refuse")))
            refuse(h, (std::string("the ") + Lang + " host refused its stub library: " + same).c_str());
        text = std::string("linkpy: ERROR: ") + path + ": " + same
               + "; a same-language stub library would alias two interpreters in one process";
        return Opened::Refused;
    }
    // Global, as linkpy.py and linkpy.lua load a linkstub: the extensions
    // the callee VM loads bind to its symbols (luaproxy to lua_*).
    if (!dlopen(path, RTLD_NOW | RTLD_GLOBAL))
    {
        text = std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror();
        return Opened::Refused;
    }
    const char *missing = nullptr;
    if (!lookup(h, abi, missing))
    {
        text = std::string("linkpy: ERROR: ") + path + " has no " + missing
               + "; not a uniqtype-mode stub library";
        return Opened::Refused;
    }
    // Its bind's failure, made in its constructor or left for later; again
    // if a register before this one was refused it. The text is finished.
    std::vector<char> buf(1 << 16);
    if (abi.bind_pending_for(h, buf.data(), buf.size()))
    {
        text = buf.data();
        return Opened::Refused;
    }
    const bool byref = cross_byref();
    for (Function *f : functions_of(h, abi))
    {
        // As the auditor: every function refused, so all are seen at once.
        if (std::string e = cross_reject(*f, byref); !e.empty())
            text += (text.empty() ? "" : "\n") + ("linkpy: ERROR: " + e);
        // First seen first, as hostgen.
        auto m = std::find_if(mods.begin(), mods.end(), [&](const auto &e) { return e.first == f->module; });
        if (m == mods.end())
            mods.push_back({f->module, {f}});
        else
            m->second.push_back(f);
    }
    return text.empty() ? Opened::Library : Opened::Refused;
}

} // namespace linkpy::uq::host
