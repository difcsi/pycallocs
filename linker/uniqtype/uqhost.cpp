#include "uqhost.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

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

// Whether the file at path defines linkpy_uniqtype_mode in its .dynsym, as
// the auditor reads it (uniqtype_mode_lib), without loading it. false if it
// cannot be read: dlopen then says why.
bool defines_uniqtype_mode(const char *path)
{
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    void *m = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0
                  ? mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    if (m == MAP_FAILED)
        return false;
    const auto *p = static_cast<const unsigned char *>(m);
    const std::size_t size = st.st_size;
    auto inside = [&](std::size_t off, std::size_t n) { return off <= size && n <= size - off; };
    bool uq = false;
    const auto *eh = reinterpret_cast<const ElfW(Ehdr) *>(p);
    if (size >= sizeof *eh && std::memcmp(p, ELFMAG, SELFMAG) == 0
        && p[EI_CLASS] == (__ELF_NATIVE_CLASS == 64 ? ELFCLASS64 : ELFCLASS32)
        && eh->e_shentsize == sizeof(ElfW(Shdr)) && inside(eh->e_shoff, eh->e_shnum * sizeof(ElfW(Shdr))))
    {
        const auto *sh = reinterpret_cast<const ElfW(Shdr) *>(p + eh->e_shoff);
        for (unsigned i = 0; i < eh->e_shnum && !uq; ++i)
        {
            if (sh[i].sh_type != SHT_DYNSYM || sh[i].sh_link >= eh->e_shnum
                || !inside(sh[i].sh_offset, sh[i].sh_size)
                || !inside(sh[sh[i].sh_link].sh_offset, sh[sh[i].sh_link].sh_size))
                continue;
            const auto *sym = reinterpret_cast<const ElfW(Sym) *>(p + sh[i].sh_offset);
            const auto *str = reinterpret_cast<const char *>(p + sh[sh[i].sh_link].sh_offset);
            const std::size_t nstr = sh[sh[i].sh_link].sh_size;
            static const char want[] = "linkpy_uniqtype_mode";
            for (std::size_t j = 0; j < sh[i].sh_size / sizeof(ElfW(Sym)) && !uq; ++j)
                uq = sym[j].st_shndx != SHN_UNDEF && sym[j].st_name < nstr
                     && nstr - sym[j].st_name >= sizeof want
                     && std::memcmp(str + sym[j].st_name, want, sizeof want) == 0;
        }
    }
    munmap(m, size);
    return uq;
}

// dlerror's text, which liballocs' dlopen wrapper can lose.
const char *dlerror_text()
{
    const char *e = dlerror();
    return e ? e : "unknown dlopen() error";
}

bool cross_byref()
{
    const char *env = std::getenv("LINKPY_CROSS_BYREF");
    return env && *env && std::strcmp(env, "0") != 0;
}

// A call from C into the library h the host refuses then aborts with why
// (linkpy_uq_refuse), rather than reach what the host would not.
void refuse(void *h, const char *Lang, const std::string &why)
{
    if (auto *f = reinterpret_cast<void (*)(void *, const char *)>(dlsym(h, "linkpy_uq_refuse")))
        f(h, (std::string("the ") + Lang + " host refused its stub library: " + why).c_str());
}

} // namespace

Opened open(const char *path, const char *lang, const char *Lang, Abi &abi, Modules &mods,
            std::string &text)
{
    // Without the liballocs runtime its functions have no type, and its
    // constructor, which finds no preload's flag to tell a dlopen by, exits
    // as at start-up, taking the host with it: refused before it loads.
    if (!liballocs_live() && defines_uniqtype_mode(path))
    {
        text = std::string("linkpy: ERROR: ") + path
               + ": no liballocs type for its functions; run with LD_PRELOAD=" + liballocs_preload();
        return Opened::Refused;
    }
    void *h = dlopen(path, RTLD_NOW);
    if (!h)
    {
        text = std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror_text();
        return Opened::NotLoaded;
    }
    if (!dlsym(h, "linkpy_uniqtype_mode"))
        return Opened::NotUniqtype;
    // As the auditor refuses a same-language linkstub. The RTLD_LOCAL
    // dlopen has already run the library's constructor, which binds it when
    // liballocs types it: in a Lua runtime under a Lua host that includes
    // the link-time check, run in its own lua_State. Its VM starts only at
    // a first call, which linkpy_uq_refuse below fails.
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
        refuse(h, Lang, same);
        text = std::string("linkpy: ERROR: ") + path + ": " + same
               + "; a same-language stub library would alias two interpreters in one process";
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
    std::string why;
    for (Function *f : functions_of(h, abi))
    {
        // As the auditor: every function refused, so all are seen at once.
        if (std::string e = cross_reject(*f, byref); !e.empty())
        {
            text += (text.empty() ? "" : "\n") + ("linkpy: ERROR: " + e);
            if (why.empty())
                why = std::move(e);
        }
        // First seen first, as hostgen.
        auto m = std::find_if(mods.begin(), mods.end(), [&](const auto &e) { return e.first == f->module; });
        if (m == mods.end())
            mods.push_back({f->module, {f}});
        else
            m->second.push_back(f);
    }
    if (!text.empty())
    {
        // Nor may C cross by reference into it unchecked.
        refuse(h, Lang, why);
        return Opened::Refused;
    }
    // Global only once accepted, as linkpy.py and linkpy.lua load a
    // linkstub: the extensions the callee VM loads bind to its symbols
    // (luaproxy to lua_*).
    if (!dlopen(path, RTLD_NOW | RTLD_GLOBAL))
    {
        text = std::string("linkpy: ERROR: cannot load ") + path + ": " + dlerror_text();
        return Opened::Refused;
    }
    return Opened::Library;
}

} // namespace linkpy::uq::host
