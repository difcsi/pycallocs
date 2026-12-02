#include "linkcheck.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>

namespace linkpy::check {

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

} // namespace linkpy::check
