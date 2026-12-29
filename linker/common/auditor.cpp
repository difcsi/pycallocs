#include <link.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/auxv.h>
#include <string.h>
#include <cstdlib>
#include <cctype>
#include <iostream>
#include <algorithm>
#include <vector>
#include <map>
#include <tuple>
#include <filesystem>
#include <fstream>
#include <format>
#include <iterator>
#include <sstream>
#include <climits>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
// One auditor source, two artifacts: audit.so checks a Python callee in a
// child process (default), and audit_lua.so (built with -DLINKPY_LANG_LUA)
// embeds Lua for the check of a Lua callee. The codegen below is
// language-neutral -- only check_functions() differs.
#ifdef LINKPY_LANG_LUA
#include "luacheck.hpp"
#else
#include "pycheck.hpp"
#endif
#include "linkmap.hpp"
#include "dwarfmap.hpp"
#include "linkstub_cache.hpp"
#include <dlfcn.h>
#include <algorithm>
#include "hostgen.hpp"
#include "linkgen.hpp"
#ifdef LINKPY_INJECT_STUBS
#include "codegen_inject.hpp" // DRAFT P3294 token-injection codegen back end
#endif

#define TEMPLATE_DEFAULT_PATH "./template.cpp"

#ifdef LINKPY_LANG_LUA
static const linkpy::gen::Callee CALLEE = linkpy::gen::Callee::Lua;
#else
static const linkpy::gen::Callee CALLEE = linkpy::gen::Callee::Python;
#endif
[[maybe_unused]] static const char *LANG_NAME = linkpy::gen::lang_name(CALLEE);

// Opt-in for by-reference CROSS-language arguments (env LINKPY_CROSS_BYREF):
// pointer parameters cross as proxy handoffs -- the host wrapper extracts the
// raw address from the host VM's proxy, and the callee marshaller re-proxies
// it -- instead of being rejected. Needs the liballocs runtime and both proxy
// extensions at runtime, hence opt-in. Pointer returns stay rejected.
static bool cross_byref_enabled()
{
    const char *env = linkpy_getenv("LINKPY_CROSS_BYREF");
    return env != NULL && *env != '\0' && strcmp(env, "0") != 0;
}

// Host language of the audited process (env LINKPY_HOST_LANG): who *calls* the
// foreign functions. Default "c" keeps today's plain extern "C" surface;
// "python"/"lua" additionally make generate() emit host-language bindings
// (wrapper functions + module registration) into the linkstub so the host VM
// can call the callee VM through the C-struct ABI pivot.
static linkpy::gen::Host host_lang()
{
    const char *env = linkpy_getenv("LINKPY_HOST_LANG");
    if (env == NULL || *env == '\0' || strcmp(env, "c") == 0)
        return linkpy::gen::Host::C;
    if (strcmp(env, "python") == 0)
        return linkpy::gen::Host::Python;
    if (strcmp(env, "lua") == 0)
        return linkpy::gen::Host::Lua;
    std::cerr << "linkpy: ERROR: unknown LINKPY_HOST_LANG '" << env
              << "' (expected c, python or lua)" << std::endl;
    // Controlled fatal diagnostics exit() rather than abort(): the exit code is
    // deterministic and ctest's PASS_REGULAR_EXPRESSION can assert on the
    // message (a SIGABRT would be reported as an exception instead).
    exit(1);
}

#ifdef DEBUG
std::vector<FunLinkEntry> linkmap;
#endif


bool INIT = false;

std::string g_workdir;

static void cleanup_workdir()
{
    if (!g_workdir.empty())
    {
        std::error_code ec;
        std::filesystem::remove_all(g_workdir, ec);
    }
}

static const std::string &linkstub_workdir()
{
    if (g_workdir.empty())
    {
        std::error_code ec;
        const char *tmpdir = linkpy_getenv("TMPDIR");
        std::filesystem::path base = (tmpdir != nullptr && *tmpdir != '\0')
                                         ? std::filesystem::path(tmpdir)
                                         : std::filesystem::temp_directory_path(ec);
        if (ec)
            base = "/tmp";
        std::string tmpl = (base / "linkpy.XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data()) != nullptr)
        {
            g_workdir = buf.data();
            atexit(cleanup_workdir);
        }
        else
        {
            // Couldn't make a private dir; fall back to the temp root so we still
            // compile somewhere rather than failing outright (no auto-cleanup then).
            g_workdir = base.string();
        }
#ifdef DEBUG
        std::cout << "linkpy work dir: " << g_workdir << std::endl;
#endif
    }
    return g_workdir;
}

int compile_stubs()
{
    const char *build_cmd = linkpy_getenv("LINKSTUB_BUILD_CMD");
#ifdef DEBUG
    const bool quiet = false;
#else
    const bool quiet = true;
#endif
    return linkpy::gen::run_build_command(linkstub_workdir(), build_cmd != NULL ? build_cmd : "make liblinkstub", quiet);
}

// The directory holding the stub init library (INIT_DWARF_PATH names it), or
// "" when unknown.
static std::string init_lib_dir()
{
    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    if (dwarf_path == NULL)
        return "";
    return linkpy::gen::init_lib_dir(dwarf_path);
}

// Build the link map from the DWARF embedded in the stub init library, whose
// path is supplied via INIT_DWARF_PATH (set by the build harness, mirroring
// TEMPLATE_PATH / LINKSTUB_BUILD_CMD).
std::vector<FunLinkEntry> load_linkmap()
{
    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    return linkpy::gen::load_linkmap(dwarf_path != NULL ? dwarf_path : "");
}

// The link-time check, on unless LINKPY_CHECK=0: a host that makes its modules
// reachable only after loading the init library (sets PYTHONPATH or LUA_PATH
// then) turns it off and finds a missing function at its first call instead.
static bool link_check_enabled()
{
    const char *env = linkpy_getenv("LINKPY_CHECK");
    return env == nullptr || strcmp(env, "0") != 0;
}

#ifdef LINKPY_LANG_LUA
// The Lua check, in the auditor (lua/luacheck.hpp), searching the init
// library's directory as the linkstub does.
static linkpy::check::CheckReport check_functions(std::vector<FunLinkEntry> &linkmap)
{
    return linkpy::lua::check_functions(linkmap, init_lib_dir());
}

// Where to look when the check could not finish.
static std::string check_hint()
{
    return "LINKPY_CHECK=0 skips the check";
}
#else
// The Python check, in a child process (cpython/pycheck.hpp).
static linkpy::check::CheckReport check_functions(std::vector<FunLinkEntry> &linkmap)
{
    // After PYTHONPATH and the interpreter's defaults: `src` as init_py adds
    // it and the init library's directory. Not the working directory: the
    // linkstub's interpreter does not search it.
    std::vector<std::string> extra_path;
    std::error_code ec;
    if (std::filesystem::is_directory("src", ec))
    {
        const std::filesystem::path src = std::filesystem::absolute("src", ec);
        if (!ec)
            extra_path.push_back(src.string());
    }
    const std::string init_dir = init_lib_dir();
    if (!init_dir.empty())
        extra_path.push_back(init_dir);
    return linkpy::py::check_functions(linkmap, extra_path);
}

// Where to look when the check could not finish.
static std::string check_hint()
{
    return "interpreter " + linkpy::py::check_interpreter()
           + "; LINKPY_PYTHON names another, LINKPY_CHECK=0 skips the check";
}
#endif

// Every start checks that each stub's function exists, cache hit or not: a
// missing one would fail at its first call, with the program halfway through
// its work. The load is refused instead, before anything is compiled or
// cached.
static void check_linkmap(std::vector<FunLinkEntry> &linkmap)
{
    if (linkmap.empty())
        return;
    const linkpy::check::CheckReport report = check_functions(linkmap);
    const std::string failure = linkpy::gen::check_failure(report, linkmap, CALLEE, check_hint());
    if (failure.empty())
        return;
    std::cerr << failure;
    exit(1);
}

void process_lmap(const std::vector<FunLinkEntry> &linkmap, const std::string &path,
                  const std::string &templatepath, const std::string& outpath)
{
#ifdef DEBUG
    ::linkmap = linkmap;
    std::cout << "Linkmap:" << std::endl;
    for (const auto &entry : linkmap)
    {
        std::cout << entry.to_string() << std::endl;
    }
#endif

    linkpy::gen::Options opts{.callee = CALLEE};
    opts.host = host_lang();
    opts.cross_byref = cross_byref_enabled();
    const char *dwarf_path = linkpy_getenv("INIT_DWARF_PATH");
    if (dwarf_path != NULL)
        opts.dwarf_path = dwarf_path;
    opts.template_path = templatepath;
    const char *host_template = linkpy_getenv("HOST_TEMPLATE_PATH");
    if (host_template != NULL)
        opts.host_template_path = host_template;
    opts.init_dir_path = init_lib_dir();

#ifdef LINKPY_INJECT_STUBS
    // DRAFT alternative: emit a compile-time descriptor + a single consteval
    // block; linkpy::inject_stubs() expands it into the struct definitions and
    // trampolines via P3294 token-sequence injection at linkstub's compile time,
    // replacing the printed-source codegen. Downstream is identical.
    const std::string bad = linkpy::gen::validate(linkmap, opts);
    if (!bad.empty())
    {
        std::cerr << bad;
        exit(1);
    }
    if (opts.host != linkpy::gen::Host::C)
    {
        std::cerr << "linkpy: ERROR: LINKPY_INJECT_STUBS does not support "
                     "host-language bindings (LINKPY_HOST_LANG != c)" << std::endl;
        exit(1);
    }
    for (const auto &entry : linkmap)
        if (entry.returns_tagged || !entry.new_value.empty())
        {
            std::cerr << "linkpy: ERROR: LINKPY_INJECT_STUBS does not support tagged structs, C functions, lists and dicts" << std::endl;
            exit(1);
        }
    if (load_dwarf_casts(opts.dwarf_path))
    {
        std::cerr << "linkpy: ERROR: LINKPY_INJECT_STUBS does not support linkpy_dlfcn.h" << std::endl;
        exit(1);
    }
    std::vector<StructDef> structs;
    std::error_code ec;
    if (dwarf_path != NULL && std::filesystem::exists(dwarf_path, ec))
        structs = load_dwarf_structs(dwarf_path);
    write_linkstub_injected(templatepath, outpath, linkmap, structs);
#else
    const std::string failure = linkpy::gen::generate(linkmap, opts, outpath);
    if (!failure.empty())
    {
        std::cerr << failure;
        exit(1);
    }
#endif
}

// Generate and compile the linkstub for `linkmap`, the checked link map.
int init(const std::vector<FunLinkEntry> &linkmap)
{
#ifdef DEBUG
    std::cout << "Linker looked for libinit, initialising\n";
#endif

    std::string template_path;
    const char *template_env = linkpy_getenv("TEMPLATE_PATH");

    if (template_env != NULL)
    {
        template_path = std::string(template_env);
    }  else {
        template_path = TEMPLATE_DEFAULT_PATH;
    }
    
    process_lmap(linkmap, ".", template_path, linkstub_workdir() + "/linkstub.cpp");

    if (compile_stubs() != 0)
    {
        std::cerr << "linkpy: failed to compile the linkstub" << std::endl;
        return 0;
    }
#ifdef DEBUG
    else
    {
        std::cout << "Compiled linkstub" << std::endl;
    }
#endif

    return 1;
}

static std::string g_linkstub_path;

// A file the build command names, as cache-key material: its contents while
// it is small (the marshaller's sources and headers, the user's headers: what
// gets edited, keyed exactly), its path, size and modification time once it
// is large (libraries and the like, keyed as the compiler binary is). Hashing
// a few megabytes on every process start was most of a cache-hit start.
constexpr std::uintmax_t LINKSTUB_HASH_MAX_BYTES = 64 * 1024;
static std::string linkstub_file_material(const std::filesystem::path &p)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec || size <= LINKSTUB_HASH_MAX_BYTES)
        return "@" + p.string();
    const auto written = std::filesystem::last_write_time(p, ec).time_since_epoch().count();
    return "stat:" + p.string() + ":" + std::to_string(size) + ":" + std::to_string(written);
}

// glibc before 2.36 (bug 29078, fixed upstream by "dlfcn: Do not use
// rtld_active () to determine ld.so state") cannot run dladdr, dlopen and the
// other dlfcn functions from an audit module while the process is starting:
// they see ld.so as not yet active, call through a hook that is still NULL and
// crash. The linkstub is located then (la_objsearch for libinit.so), so there
// the auditor finds its own image without the loader: through __ehdr_start,
// the linker-defined symbol at its own ELF header (what dladdr reports as
// dli_fbase), and through /proc/self/maps for the file that is mapped there.
// Some 2.35 builds carry the fix as a backport; for them this is merely
// unnecessary, and gives the same answers.
#if defined(__GLIBC__) && !__GLIBC_PREREQ(2, 36)
#define LINKPY_SELF_WITHOUT_DLADDR 1
extern "C" const ElfW(Ehdr) __ehdr_start;

// The file mapped at `addr`, from /proc/self/maps, or "" when none is.
static std::string mapped_file_at(const void *addr)
{
    const auto where = reinterpret_cast<std::uintptr_t>(addr);
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line))
    {
        // start-end perms offset dev inode [path]
        std::uintptr_t start = 0, end = 0;
        int path_at = -1;
        if (std::sscanf(line.c_str(), "%" SCNxPTR "-%" SCNxPTR " %*s %*s %*s %*s %n", &start, &end, &path_at) < 2
            || where < start || where >= end)
            continue;
        return path_at >= 0 && path_at < static_cast<int>(line.size()) && line[path_at] == '/'
                   ? line.substr(path_at)
                   : "";
    }
    return "";
}
#endif

// Everything the generated linkstub depends on, for the cache key: the
// auditor itself (its code generator), the VM template(s), the stub library's
// DWARF (signatures and struct layouts) and the build command.
static std::vector<std::string> linkstub_cache_material()
{
    std::vector<std::string> m;
    m.push_back("linkpy-linkstub-cache-1");
    m.push_back(LANG_NAME);
    // The auditor itself (its code generator) by its build-id, which the
    // linker derived from its contents; hashing the file instead was most of a
    // cache-hit start once the binary carried debug info.
#ifdef LINKPY_SELF_WITHOUT_DLADDR
    const std::string build_id = linkstub_cache_build_id_at(&__ehdr_start);
#else
    const std::string build_id = linkstub_cache_build_id(reinterpret_cast<void *>(&init));
#endif
    if (!build_id.empty())
        m.push_back("auditor-build-id:" + build_id);
    else
    {
        std::string self;
#ifdef LINKPY_SELF_WITHOUT_DLADDR
        self = mapped_file_at(&__ehdr_start);
#else
        Dl_info info;
        if (dladdr(reinterpret_cast<void *>(&init), &info) != 0 && info.dli_fname != nullptr)
            self = info.dli_fname;
#endif
        if (!self.empty())
            m.push_back("@" + self);
        // Hashing it costs more than the rest of a cache-hit start.
        std::cerr << "linkpy: WARNING: " << (self.empty() ? "the auditor" : self)
                  << " has no build-id, so every start hashes the whole file for the linkstub "
                     "cache key; link it with -Wl,--build-id" << std::endl;
    }
    const char *tmpl = linkpy_getenv("TEMPLATE_PATH");
    m.push_back(std::string("@") + (tmpl != nullptr ? tmpl : TEMPLATE_DEFAULT_PATH));
    const char *host = linkpy_getenv("LINKPY_HOST_LANG");
    m.push_back(host != nullptr ? host : "");
    const char *host_tmpl = linkpy_getenv("HOST_TEMPLATE_PATH");
    m.push_back(host_tmpl != nullptr ? std::string("@") + host_tmpl : "");
    const char *dwarf = linkpy_getenv("INIT_DWARF_PATH");
    m.push_back(dwarf != nullptr ? std::string("@") + dwarf : "");
    const char *cmd = linkpy_getenv("LINKSTUB_BUILD_CMD");
    const std::string command = cmd != nullptr ? cmd : "make liblinkstub";
    m.push_back(command);
    m.push_back(init_lib_dir());

    // The build command names sources it compiles (the marshaller) and
    // include directories (the marshaller's and Python's headers): their
    // contents are part of the key, as is the compiler binary itself.
    std::error_code ec;
    std::vector<std::string> tokens;
    {
        std::size_t start = 0;
        while (start <= command.size())
        {
            std::size_t sp = command.find(' ', start);
            if (sp == std::string::npos)
                sp = command.size();
            if (sp > start)
                tokens.push_back(command.substr(start, sp - start));
            start = sp + 1;
        }
    }
    for (std::size_t i = 0; i < tokens.size(); i++)
    {
        const std::string &tok = tokens[i];
        if (i == 0)
        {
            std::filesystem::path compiler = tok;
            if (tok.find('/') == std::string::npos)
            {
                const char *path = linkpy_getenv("PATH");
                std::string dirs = path != nullptr ? path : "/usr/bin:/bin";
                std::size_t s = 0;
                while (s <= dirs.size())
                {
                    std::size_t c = dirs.find(':', s);
                    if (c == std::string::npos)
                        c = dirs.size();
                    std::filesystem::path candidate = std::filesystem::path(dirs.substr(s, c - s)) / tok;
                    if (std::filesystem::is_regular_file(candidate, ec))
                    {
                        compiler = candidate;
                        break;
                    }
                    s = c + 1;
                }
            }
            if (std::filesystem::is_regular_file(compiler, ec))
            {
                const auto size = std::filesystem::file_size(compiler, ec);
                const auto written = std::filesystem::last_write_time(compiler, ec).time_since_epoch().count();
                m.push_back("compiler:" + compiler.string() + ":" + std::to_string(size) + ":"
                            + std::to_string(written));
            }
            continue;
        }
        if (tok.compare(0, 2, "-I") == 0 && tok.size() > 2)
        {
            for (const auto &entry : std::filesystem::directory_iterator(tok.substr(2), ec))
            {
                const std::string ext = entry.path().extension().string();
                if ((ext == ".h" || ext == ".hpp") && entry.is_regular_file(ec))
                    m.push_back(linkstub_file_material(entry.path()));
            }
            ec.clear();
            continue;
        }
        if (tok[0] != '-' && std::filesystem::is_regular_file(tok, ec))
            m.push_back(linkstub_file_material(tok));
        ec.clear();
    }
    std::sort(m.begin() + 1, m.end()); // directory order is not stable; the set is
    return m;
}

// The linkstub to hand the loader: a cached one when this exact generation
// has been compiled before on this machine, otherwise a fresh JIT compile
// (init), stored for the next process.
static std::string linkstub_locate()
{
    std::vector<FunLinkEntry> linkmap = load_linkmap();
    if (link_check_enabled())
        check_linkmap(linkmap);
    const bool caching = !linkstub_cache_dir().empty();
    const std::string key = caching ? linkstub_cache_key(linkstub_cache_material()) : "";
    std::string path = caching ? linkstub_cache_lookup(key) : "";
    if (!path.empty())
    {
#ifdef DEBUG
        std::cout << "linkpy: linkstub cache hit " << path << std::endl;
#endif
        return path;
    }
    // On a cold cache the first process compiles under the key's lock; the
    // others block on it and then find the entry.
    const int lock = caching ? linkstub_cache_lock(key) : -1;
    if (lock >= 0)
    {
        path = linkstub_cache_lookup(key);
        if (!path.empty())
        {
            linkstub_cache_unlock(lock);
            return path;
        }
    }
    const std::string built = linkstub_workdir() + "/liblinkstub.so";
    if (init(linkmap) == 0)
    {
        linkstub_cache_unlock(lock);
        return built; // missing; the loader reports it, as before
    }
    path = caching ? linkstub_cache_store(key, built, linkstub_workdir() + "/linkstub.cpp") : "";
    linkstub_cache_unlock(lock);
    return path.empty() ? built : path;
}

extern char **environ;

unsigned int la_version(unsigned int version)
{
    // la_version runs when the process starts, while the environment block is
    // still intact: everything the auditor reads from the environment later
    // comes from this snapshot (linkpy_getenv), see linkstub_cache.hpp.
    linkpy_capture_environment(environ);
    return LAV_CURRENT;
}

static bool is_init_lib(const char *name)
{
    return std::filesystem::path(name).filename() == "libinit.so";
}

// A regular file's contents, mapped read-only for the ELF readers below:
// open/mmap, and no parser that throws (glibc bug 30515: an exception during
// a start-up load aborts, caught or not). Only std::bad_alloc, out of memory,
// can still be thrown here and below, from the strings, vectors and maps, as
// it could from the std::filesystem code before. Empty when there is no such file.
struct MappedFile
{
    const unsigned char *p = nullptr;
    std::size_t size = 0;
    bool exists = false;
    struct stat st = {};
    explicit MappedFile(const char *path)
    {
        const int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
        {
            exists = true;
            void *m = st.st_size > 0 ? mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
            if (m != MAP_FAILED)
                p = static_cast<const unsigned char *>(m), size = st.st_size;
        }
        close(fd);
    }
    ~MappedFile()
    {
        if (p != nullptr)
            munmap(const_cast<unsigned char *>(p), size);
    }
    MappedFile(const MappedFile &) = delete;
    MappedFile &operator=(const MappedFile &) = delete;

    // The section headers of a native ELF file, every one inside it, or nullptr.
    const ElfW(Shdr) *sections(unsigned &n) const
    {
        if (size < sizeof(ElfW(Ehdr)) || memcmp(p, ELFMAG, SELFMAG) != 0
            || p[EI_CLASS] != (__ELF_NATIVE_CLASS == 64 ? ELFCLASS64 : ELFCLASS32))
            return nullptr;
        const auto *eh = reinterpret_cast<const ElfW(Ehdr) *>(p);
        if (eh->e_shentsize != sizeof(ElfW(Shdr)) || eh->e_shoff > size
            || eh->e_shnum > (size - eh->e_shoff) / sizeof(ElfW(Shdr)))
            return nullptr;
        n = eh->e_shnum;
        return reinterpret_cast<const ElfW(Shdr) *>(p + eh->e_shoff);
    }
    bool inside(const ElfW(Shdr) &s) const { return s.sh_offset <= size && s.sh_size <= size - s.sh_offset; }
    // The NUL-terminated string at `off` in string table `s`, or nullptr.
    const char *str(const ElfW(Shdr) &s, std::size_t off) const
    {
        const char *t = reinterpret_cast<const char *>(p + s.sh_offset);
        return off < s.sh_size && memchr(t + off, '\0', s.sh_size - off) ? t + off : nullptr;
    }
};

// Whether the libinit.so at `path` is a uniqtype-mode one: pystubgen
// --uniqtype's init file defines linkpy_uniqtype_mode, read from its .dynsym.
// Complete as built, it loads as itself. 1 if so, 0 if not, -1 when no such
// file is there. Each file's answer is kept, by its identity and version: a
// path can be relative, or name a library rebuilt in place.
static int uniqtype_mode_lib(const char *path)
{
    using FileVersion = std::tuple<dev_t, ino_t, time_t, long>;
    static std::map<FileVersion, int> known;
    const MappedFile f(path);
    if (!f.exists)
        return -1;
    const FileVersion v{f.st.st_dev, f.st.st_ino, f.st.st_mtim.tv_sec, f.st.st_mtim.tv_nsec};
    const auto it = known.find(v);
    if (it != known.end())
        return it->second;
    int uq = 0;
    unsigned n = 0;
    const ElfW(Shdr) *sh = f.sections(n);
    for (unsigned i = 0; sh != nullptr && i < n && !uq; ++i)
    {
        if (sh[i].sh_type != SHT_DYNSYM || sh[i].sh_link >= n || !f.inside(sh[i]) || !f.inside(sh[sh[i].sh_link]))
            continue;
        const auto *sym = reinterpret_cast<const ElfW(Sym) *>(f.p + sh[i].sh_offset);
        for (std::size_t j = 0; j < sh[i].sh_size / sizeof(ElfW(Sym)) && !uq; ++j)
        {
            const char *s = f.str(sh[sh[i].sh_link], sym[j].st_name);
            uq = sym[j].st_shndx != SHN_UNDEF && s != nullptr && strcmp(s, "linkpy_uniqtype_mode") == 0;
        }
    }
    known.emplace(v, uq);
    return uq;
}

// Whether an object has the tag DT_RPATH or DT_RUNPATH in its file's
// .dynamic, and its string (empty when unreadable) in `path`.
static bool dynamic_path(const MappedFile &f, ElfW(Sxword) tag, std::string &path)
{
    unsigned n = 0;
    const ElfW(Shdr) *sh = f.sections(n);
    for (unsigned i = 0; sh != nullptr && i < n; ++i)
    {
        if (sh[i].sh_type != SHT_DYNAMIC || sh[i].sh_link >= n || !f.inside(sh[i]) || !f.inside(sh[sh[i].sh_link]))
            continue;
        const auto *dyn = reinterpret_cast<const ElfW(Dyn) *>(f.p + sh[i].sh_offset);
        for (std::size_t j = 0; j < sh[i].sh_size / sizeof(ElfW(Dyn)) && dyn[j].d_tag != DT_NULL; ++j)
            if (dyn[j].d_tag == tag)
            {
                const char *s = f.str(sh[sh[i].sh_link], dyn[j].d_un.d_val);
                path = s != nullptr ? s : "";
                return true;
            }
    }
    return false;
}

// The length of the dynamic string token `ref` ($ORIGIN, ${ORIGIN}) at
// d[at] = '$', or 0 when there is none: as glibc's is_dst, a bare token
// ends where a name could not go on, so $ORIGINAL is not $ORIGIN.
static std::size_t dst_len(const std::string &d, std::size_t at, const char *ref)
{
    const std::size_t n = strlen(ref);
    if (d.compare(at + 1, n + 2, std::string("{") + ref + "}") == 0)
        return n + 3;
    const std::size_t end = at + 1 + n;
    if (d.compare(at + 1, n, ref) != 0
        || (end < d.size() && (isalnum(static_cast<unsigned char>(d[end])) || d[end] == '_')))
        return 0;
    return n + 1;
}

// The directories of a search path list, split at any of `seps` (":" in a
// DT_RPATH or DT_RUNPATH, ":;" in LD_LIBRARY_PATH, as glibc splits them),
// $ORIGIN expanded; an entry with another token ($LIB, $PLATFORM) is left out.
static void add_dirs(std::vector<std::string> &dirs, const std::string &list, const char *seps,
                     const std::string &origin)
{
    for (std::size_t at = 0; !list.empty() && at <= list.size();)
    {
        std::size_t end = list.find_first_of(seps, at);
        if (end == std::string::npos)
            end = list.size();
        const std::string d = list.substr(at, end - at);
        at = end + 1;
        // Built anew, so an origin with a '$' in it is not expanded again.
        std::string dir;
        bool known = true;
        for (std::size_t i = 0; i < d.size() && known; ++i)
        {
            const std::size_t len = d[i] == '$' ? dst_len(d, i, "ORIGIN") : 0;
            if (len > 0)
                dir += origin, i += len - 1;
            else if (d[i] == '$' && (dst_len(d, i, "LIB") > 0 || dst_len(d, i, "PLATFORM") > 0))
                known = false;
            else
                dir += d[i];
        }
        if (known)
            dirs.push_back(dir.empty() ? "." : dir);
    }
}

// What the loader searches for an object's bare-named dependencies.
struct ObjectPaths
{
    std::string rpath, runpath, origin;
    bool has_runpath = false; // the tag, even with an empty string, as glibc tests it
    explicit ObjectPaths(const link_map *l)
    {
        std::string file = l->l_name; // "" for the program
        if (file.empty())
        {
            char exe[PATH_MAX];
            const ssize_t len = readlink("/proc/self/exe", exe, sizeof exe);
            file.assign(exe, len > 0 ? len : 0);
        }
        const std::size_t slash = file.rfind('/');
        origin = slash == std::string::npos ? "." : file.substr(0, slash);
        const MappedFile f(file.c_str());
        has_runpath = dynamic_path(f, DT_RUNPATH, runpath);
        if (!has_runpath) // ignored beside a DT_RUNPATH
            dynamic_path(f, DT_RPATH, rpath);
    }
};

// Whether the libinit.so the loader finds for a bare name, asked for by
// `req`, is a uniqtype-mode one: the first libinit.so in the directories it
// searches before its cache, in its order (glibc's _dl_map_object): the
// DT_RPATH of `req` and of the program (of the objects that loaded `req`
// too, which are not known here), LD_LIBRARY_PATH, the DT_RUNPATH of `req`.
// Decided here, before that search, because a library redirected during it
// keeps the path found as its name (l_name), not the linkstub's, and
// liballocs reads the linkstub's metadata from the file of that name.
static bool finds_uniqtype_mode_lib(const link_map *req)
{
    const link_map *prog = req;
    while (prog->l_prev != nullptr)
        prog = prog->l_prev;
    const ObjectPaths r(req), p(prog);
    std::vector<std::string> dirs;
    if (!r.has_runpath) // which stops the search of every DT_RPATH
    {
        add_dirs(dirs, r.rpath, ":", r.origin);
        if (prog != req)
            add_dirs(dirs, p.rpath, ":", p.origin);
    }
    const char *lib_path = linkpy_getenv("LD_LIBRARY_PATH");
    if (lib_path != nullptr && getauxval(AT_SECURE) == 0)
        add_dirs(dirs, lib_path, ":;", p.origin);
    add_dirs(dirs, r.runpath, ":", r.origin);
    for (const std::string &d : dirs)
    {
        const int uq = uniqtype_mode_lib((d + "/libinit.so").c_str());
        if (uq >= 0)
            return uq > 0;
    }
    return false;
}

char *la_objsearch(const char *name, uintptr_t *cookie, unsigned int flag)
{
    if (!is_init_lib(name))
        return (char *)name;
    // A uniqtype-mode libinit.so loads as itself. A bare name is decided
    // before the loader's search; the paths it then tries are checked too, in
    // case it finds a library elsewhere than finds_uniqtype_mode_lib expects
    // (redirected there, a JIT-mode one at least gets its linkstub). The
    // cookie is the requesting object's link_map: no la_objopen changes it.
    bool as_itself;
    if (flag != LA_SER_ORIG)
        as_itself = uniqtype_mode_lib(name) != 0; // or not here: the loader tries the next
    else if (strchr(name, '/') == nullptr)
        as_itself = cookie != nullptr && finds_uniqtype_mode_lib(reinterpret_cast<const link_map *>(*cookie));
    else
        as_itself = uniqtype_mode_lib(name) > 0;
    if (as_itself)
        return (char *)name;
    if (!INIT)
    {
        g_linkstub_path = linkstub_locate();
        INIT = true;
    }
    char *new_name = new char[g_linkstub_path.length() + 1];
    strcpy(new_name, g_linkstub_path.c_str());
    return new_name;
}

#ifdef DEBUG
uintptr_t *liblinkstub = NULL;

std::vector<std::string> get_symbols_from_link_map(link_map *map)
{
    ElfW(Dyn) *dyn = map->l_ld;
    ElfW(Sym) *symtab = nullptr;
    const char *strtab = nullptr;
    size_t syment = sizeof(ElfW(Sym));
    size_t strsz = 0;

    for (; dyn->d_tag != DT_NULL; ++dyn)
    {
        switch (dyn->d_tag)
        {
        case DT_SYMTAB:
            symtab = reinterpret_cast<ElfW(Sym) *>(dyn->d_un.d_ptr);
            break;
        case DT_STRTAB:
            strtab = reinterpret_cast<const char *>(dyn->d_un.d_ptr);
            break;
        case DT_SYMENT:
            syment = dyn->d_un.d_val;
            break;
        case DT_STRSZ:
            strsz = dyn->d_un.d_val;
            break;
        }
    }

    if (!symtab || !strtab)
    {
        std::cerr << "Failed to locate symbol or string table.\n";
        return {};
    }

    std::vector<std::string> symbolnames;

    size_t i = 0;
    while (true)
    {
        ElfW(Sym) *sym = reinterpret_cast<ElfW(Sym) *>(
            reinterpret_cast<char *>(symtab) + i * syment);

        // Heuristic: stop if we go beyond the string table
        if (reinterpret_cast<const char *>(sym) >= strtab)
            break;

        const char *name = strtab + sym->st_name;
        if (sym->st_name != 0 && name && name[0] != '\0' && name[0] != '_')
        {
            symbolnames.push_back(name);
        }

        ++i;
    }
    return symbolnames;
}

std::vector<std::string> symbols;

unsigned int la_objopen(struct link_map *map, Lmid_t lmid, uintptr_t *cookie)
{
    if (strcmp(map->l_name, "") == 0)
    {
        return LA_FLG_BINDFROM;
    }
    if (strcmp(map->l_name + strlen(map->l_name) - strlen("liblinkstub.so"), "liblinkstub.so") == 0)
    {
        liblinkstub = cookie;

        std::cout << "Linker found liblinkstub! " << cookie << " Yay!\n";
        std::cout << "Liblinkstub at 0x" << std::hex << map->l_addr << " 0x" << std::hex << map->l_ld->d_un.d_val << std::endl;
        symbols = get_symbols_from_link_map(map);
        // print out symbols that are in symbols and in link map
        std::cout << "Foreign Functions in liblinkstub:" << std::endl;
        for (const auto &symbol : symbols)
        {
            auto fn = find_function(linkmap, symbol);
            if(fn != nullptr)
            {
                std::cout << LANG_NAME << " foreign function:" << fn->module_name <<"." << fn->name << std::endl;
            } else {
                std::cout << "Junk symbol: " << symbol << std::endl;
            }
        }

    
        return LA_FLG_BINDTO;
    }
    return 0;
}

unsigned int la_objclose(uintptr_t *cookie)
{
    if (cookie == liblinkstub)
    {
        std::cout << "Linker closing liblinkstub! Bye!\n";
        return 0;
    }
    return 0;
}

uintptr_t la_symbind64(Elf64_Sym *sym, unsigned int ndx, uintptr_t *refcook, uintptr_t *defcook, unsigned int *flags, const char *symname)
{
    auto fn = find_function(linkmap, symname);
    if ( fn != nullptr)
    {
        std::cout<< "Linker is binding function " << symname << ".  This is a " << LANG_NAME << " function!" << std::endl;
        std::cout << fn->to_string() << " ";
        if(!fn->is_loaded){
            std::cout << "Function " << fn->module_name << "." << fn->name << " is not loaded, should crash or abort" << std::endl;
        } else {
            std::cout << "Function " << fn->module_name << "." << fn->name << " is loaded, all good" << std::endl;
        }
    }

    return sym->st_value;
}
#endif