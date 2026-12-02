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
for module, function in zip(args[0::2], args[1::2]):
    try:
        m = importlib.import_module(module)
    except BaseException as e:
        out.write("missing\tcannot import module %s: %s: %s\n" % (module, type(e).__name__, field(e)))
        continue
    f = getattr(m, function, None)
    if f is None:
        out.write("missing\tmodule %s has no function %s\n" % (module, function))
        continue
    if not callable(f):
        out.write("missing\t%s.%s is not callable\n" % (module, function))
        continue
    code = getattr(f, "__code__", None)
    file = getattr(code, "co_filename", "")
    line = getattr(code, "co_firstlineno", 0)
    if not isinstance(file, str) or "\t" in file or "\n" in file or not os.path.isfile(file):
        file, line = "", 0
    out.write("ok\t%s\t%d\n" % (file and os.path.abspath(file), line))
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

} // namespace

std::string check_interpreter()
{
    const char *env = linkpy_getenv("LINKPY_PYTHON");
    return env != nullptr && *env != '\0' ? env : LINKPY_PYTHON_EXE;
}

CheckReport check_functions(std::vector<FunLinkEntry> &linkmap,
                            const std::vector<std::string> &extra_path)
{
    CheckReport report;
    const std::string python = check_interpreter();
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
    bool ended = false;
    std::size_t start = 0;
    while (start < text.size())
    {
        std::size_t nl = text.find('\n', start);
        if (nl == std::string::npos)
            break; // a line cut short: the child died writing it
        const std::vector<std::string> f = fields(text.substr(start, nl - start));
        start = nl + 1;
        if (f[0] == "path" && f.size() == 2)
            report.search_path.push_back(f[1]);
        else if (f[0] == "ok" && f.size() == 3 && next < linkmap.size())
        {
            FunLinkEntry &fun = linkmap[next++];
            fun.is_loaded = true;
            char *end = nullptr;
            const long line = std::strtol(f[2].c_str(), &end, 10);
            if (!f[1].empty() && end != f[2].c_str() && *end == '\0' && line > 0 && line <= INT_MAX)
            {
                fun.source_file = f[1];
                fun.source_line = static_cast<int>(line);
            }
        }
        else if (f[0] == "missing" && f.size() == 2 && next < linkmap.size())
            report.missing.emplace_back(next++, f[1]);
        else if (f[0] == "end")
            ended = true;
    }
    report.complete = ended && next == linkmap.size() && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!report.complete && err >= 0 && lseek(err, 0, SEEK_SET) == 0)
        report.errors = read_all(err);
    if (err >= 0)
        close(err);
    return report;
}

} // namespace linkpy::py
