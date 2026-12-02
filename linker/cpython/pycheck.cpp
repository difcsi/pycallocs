#include "pycheck.hpp"
#include "linkstub_cache.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// Nothing here may throw: the check runs from la_objsearch, where an
// exception thrown during a start-up load aborts the process (glibc bug 30515)
// however close by it is caught.

namespace linkpy::py {

namespace {

// argv: the number of extra path entries, the entries, then module/function
// pairs. Results go to the original stdout, one line per item; the modules'
// own output goes to /dev/null:
//   path <tab> <sys.path entry>
//   ok <tab> <file> <tab> <first line>     (file "" when not on disk)
//   missing <tab> <why>
// and when nothing is missing, what the check cache stats on the next start
// (or `uncacheable`): each module the check imported, and each directory
// searched for it up to the one it was found in (-1: not there):
//   file <tab> <path> <tab> <size> <tab> <mtime_ns>
//   dir <tab> <path> <tab> <mtime_ns>
// then
//   end
const char CHECK_SCRIPT[] = R"(import importlib, os, sys
out = os.fdopen(os.dup(1), "w")
null = os.open(os.devnull, os.O_WRONLY)
os.dup2(null, 1)
os.close(null)
if not getattr(sys.flags, "safe_path", False):
    del sys.path[0]
n = int(sys.argv[1])
sys.path.extend(sys.argv[2:2 + n])
args = sys.argv[2 + n:]
def field(s):
    return str(s).replace("\t", " ").replace("\n", " ")
for p in sys.path:
    out.write("path\t%s\n" % field(p))
before = set(sys.modules)
missing = False
for module, function in zip(args[0::2], args[1::2]):
    try:
        m = importlib.import_module(module)
    except BaseException as e:
        out.write("missing\tcannot import module %s: %s: %s\n" % (module, type(e).__name__, field(e)))
        missing = True
        continue
    f = getattr(m, function, None)
    if f is None:
        out.write("missing\tmodule %s has no function %s\n" % (module, function))
        missing = True
        continue
    if not callable(f):
        out.write("missing\t%s.%s is not callable\n" % (module, function))
        missing = True
        continue
    code = getattr(f, "__code__", None)
    file = getattr(code, "co_filename", "")
    line = getattr(code, "co_firstlineno", 0)
    if not isinstance(file, str) or "\t" in file or "\n" in file or not os.path.isfile(file):
        file, line = "", 0
    out.write("ok\t%s\t%d\n" % (file and os.path.abspath(file), line))
def mtime(p):
    try:
        return os.stat(p).st_mtime_ns
    except OSError:
        return -1
deps = {}
for name in [] if missing else [n for n in sys.modules if n not in before]:
    m = sys.modules[name]
    spec = getattr(m, "__spec__", None)
    if getattr(spec, "origin", None) in ("built-in", "frozen"):
        continue  # found before the path is searched
    parent = name.rpartition(".")[0]
    search = sys.path if not parent else list(getattr(sys.modules.get(parent), "__path__", None) or [])
    file = getattr(m, "__file__", None)
    where = None
    if file is not None:
        if not isinstance(file, str) or field(file) != file or not os.path.isfile(file):
            deps = None
            break
        st = os.stat(file)
        deps["file\t%s\t%d\t%d" % (os.path.abspath(file), st.st_size, st.st_mtime_ns)] = 1
        where = os.path.dirname(os.path.abspath(file))
        if getattr(spec, "submodule_search_locations", None) is not None:
            where = os.path.dirname(where)
    for entry in search:
        d = os.path.abspath(entry)
        if field(d) != d:
            deps = None
            break
        deps["dir\t%s\t%d" % (d, mtime(d))] = 1
        if d == where:
            break
    else:
        if where is None:
            continue
        deps = None  # not found by searching the path
    if deps is None:
        break
if not missing:
    out.write("uncacheable\n" if deps is None else "".join(d + "\n" for d in deps))
out.write("end\n")
out.flush()
)";

std::string read_all(int fd)
{
    std::string text;
    char buf[4096];
    for (;;)
    {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        text.append(buf, static_cast<std::size_t>(n));
    }
    return text;
}

// `line` split at tabs.
std::vector<std::string> fields(const std::string &line)
{
    std::vector<std::string> f;
    std::size_t start = 0;
    for (;;)
    {
        const std::size_t tab = line.find('\t', start);
        f.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos)
            return f;
        start = tab + 1;
    }
}

// `text` as lines, each split at tabs; a last line without its newline (a
// child that died writing it) is dropped.
std::vector<std::vector<std::string>> records(const std::string &text)
{
    std::vector<std::vector<std::string>> lines;
    std::size_t start = 0;
    for (;;)
    {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string::npos)
            return lines;
        lines.push_back(fields(text.substr(start, nl - start)));
        start = nl + 1;
    }
}

bool parse_int(const std::string &s, long long &value)
{
    char *end = nullptr;
    errno = 0;
    value = std::strtoll(s.c_str(), &end, 10);
    return !s.empty() && *end == '\0' && errno == 0;
}

// An `ok` line: fun is found, defined where it says.
void mark_found(FunLinkEntry &fun, const std::vector<std::string> &f)
{
    fun.is_loaded = true;
    long long line = 0;
    if (!f[1].empty() && parse_int(f[2], line) && line > 0 && line <= INT_MAX)
    {
        fun.source_file = f[1];
        fun.source_line = static_cast<int>(line);
    }
}

long long mtime_ns(const struct stat &st)
{
    return static_cast<long long>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
}

constexpr const char *RECORD_HEADER = "linkpy-check-1";

// The check cache key: the interpreter (by path, size and modification
// time), what decides its module search path, and what is checked.
std::string cache_key(const std::vector<FunLinkEntry> &linkmap,
                      const std::vector<std::string> &extra_path, const std::string &python)
{
    struct stat st;
    char cwd[PATH_MAX];
    if (stat(python.c_str(), &st) != 0 || getcwd(cwd, sizeof cwd) == nullptr)
        return "";
    std::vector<std::string> m;
    m.push_back("linkpy-check-cache-1");
    m.push_back(CHECK_SCRIPT);
    m.push_back("python:" + python + ":" + std::to_string(st.st_size) + ":" + std::to_string(mtime_ns(st)));
    // PYTHONPATH, PYTHONHOME and the like, and HOME for the user site.
    for (const auto &entry : linkpy_child_environment({}))
        if (entry.compare(0, 6, "PYTHON") == 0 || entry.compare(0, 5, "HOME=") == 0)
            m.push_back("env:" + entry);
    m.push_back(std::string("cwd:") + cwd);
    for (const auto &dir : extra_path)
        m.push_back("path:" + dir);
    for (const auto &entry : linkmap)
        m.push_back("fn:" + entry.module_name + "." + entry.name);
    return linkstub_cache_key(m);
}

// A recorded check that still holds: every file it imported and directory it
// searched stats as recorded. Marks the entries found, as the check did.
bool replay(const std::string &record, std::vector<FunLinkEntry> &linkmap)
{
    const auto lines = records(record);
    if (lines.empty() || lines[0].size() != 1 || lines[0][0] != RECORD_HEADER)
        return false;
    std::vector<FunLinkEntry> marked = linkmap;
    std::size_t next = 0;
    for (std::size_t i = 1; i < lines.size(); i++)
    {
        const auto &f = lines[i];
        struct stat st;
        long long size = 0, mtime = 0;
        if (f[0] == "ok" && f.size() == 3 && next < marked.size())
            mark_found(marked[next++], f);
        else if (f[0] == "file" && f.size() == 4 && parse_int(f[2], size) && parse_int(f[3], mtime))
        {
            if (stat(f[1].c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size != size
                || mtime_ns(st) != mtime)
                return false;
        }
        else if (f[0] == "dir" && f.size() == 3 && parse_int(f[2], mtime))
        {
            if (stat(f[1].c_str(), &st) != 0 ? mtime != -1 : mtime_ns(st) != mtime)
                return false;
        }
        else
            return false;
    }
    if (next != marked.size())
        return false;
    linkmap = std::move(marked);
    return true;
}

// Runs the check in the child; `record` gets what a passing one stores.
CheckReport run_check(std::vector<FunLinkEntry> &linkmap,
                      const std::vector<std::string> &extra_path, const std::string &python,
                      std::string &record)
{
    CheckReport report;
    std::vector<std::string> args = {python, "-c", CHECK_SCRIPT, std::to_string(extra_path.size())};
    args.insert(args.end(), extra_path.begin(), extra_path.end());
    for (const auto &entry : linkmap)
    {
        args.push_back(entry.module_name);
        args.push_back(entry.name);
    }
    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    std::vector<std::string> env = linkpy_child_environment({"LD_AUDIT", "LD_DEBUG", "LD_PRELOAD"});
    std::vector<char *> envp;
    for (auto &entry : env)
        envp.push_back(entry.data());
    envp.push_back(nullptr);
    const std::string exec_failed = "cannot run " + python + "\n";

    int out[2];
    if (pipe2(out, O_CLOEXEC) != 0)
        return report;
    // The interpreter's stderr is kept aside and shown only when the check
    // could not finish: a module's warnings would otherwise print twice.
    const int err = memfd_create("linkpy-check", MFD_CLOEXEC);
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in = open("/dev/null", O_RDONLY);
        if (in >= 0)
            dup2(in, 0);
        dup2(out[1], 1);
        if (err >= 0)
            dup2(err, 2);
        execve(python.c_str(), argv.data(), envp.data());
        (void) !write(2, exec_failed.data(), exec_failed.size());
        _exit(127);
    }
    close(out[1]);
    const std::string text = pid > 0 ? read_all(out[0]) : "";
    close(out[0]);
    int status = -1;
    if (pid > 0)
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
            ;

    std::size_t next = 0;
    bool ended = false, cacheable = true;
    record = std::string(RECORD_HEADER) + "\n";
    std::size_t start = 0;
    for (const auto &f : records(text))
    {
        const std::size_t line_start = start;
        start = text.find('\n', start) + 1;
        if (f[0] == "path" && f.size() == 2)
            report.search_path.push_back(f[1]);
        else if (f[0] == "ok" && f.size() == 3 && next < linkmap.size())
            mark_found(linkmap[next++], f);
        else if (f[0] == "missing" && f.size() == 2 && next < linkmap.size())
            report.missing.emplace_back(next++, f[1]);
        else if (f[0] == "uncacheable")
            cacheable = false;
        else if (f[0] == "end")
            ended = true;
        if (f[0] == "ok" || f[0] == "file" || f[0] == "dir")
            record.append(text, line_start, start - line_start);
    }
    report.complete = ended && next == linkmap.size() && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!cacheable)
        record.clear();
    if (!report.complete && err >= 0 && lseek(err, 0, SEEK_SET) == 0)
        report.errors = read_all(err);
    if (err >= 0)
        close(err);
    return report;
}

} // namespace

std::string check_interpreter()
{
    const char *env = linkpy_getenv("LINKPY_PYTHON");
    return env != nullptr && *env != '\0' ? env : LINKPY_PYTHON_EXE;
}

CheckReport check_functions(std::vector<FunLinkEntry> &linkmap,
                            const std::vector<std::string> &extra_path)
{
    const std::string python = check_interpreter();
    const char *use_cache = linkpy_getenv("LINKPY_CHECK_CACHE");
    const std::string key = (use_cache == nullptr || std::strcmp(use_cache, "0") != 0)
                                && !linkstub_cache_dir().empty()
                                ? cache_key(linkmap, extra_path, python)
                                : "";
    if (!key.empty() && replay(check_cache_lookup(key), linkmap))
    {
        CheckReport report;
        report.complete = true;
        return report;
    }
    std::string record;
    CheckReport report = run_check(linkmap, extra_path, python, record);
    // Only a pass is stored: a failure is checked again on every start.
    if (!key.empty() && report.complete && report.missing.empty() && !record.empty())
        check_cache_store(key, record);
    return report;
}

} // namespace linkpy::py
