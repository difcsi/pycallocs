#include "toolfile.hpp"
#include <stdlib.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>
#include "linkstub_cache.hpp"

namespace fs = std::filesystem;

bool same_file(const std::string &a, const std::string &b)
{
    std::error_code ec;
    if (a.empty() || b.empty())
        return false;
    if (fs::equivalent(a, b, ec))
        return true;
    const fs::path pa = fs::weakly_canonical(a, ec);
    return !ec && pa == fs::weakly_canonical(b, ec) && !ec;
}

std::string make_workdir(const std::string &tool)
{
    const char *tmpdir = linkpy_getenv("TMPDIR");
    std::string tmpl = std::string(tmpdir != nullptr && *tmpdir != '\0' ? tmpdir : "/tmp") + "/" + tool + ".XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) != nullptr ? buf.data() : "";
}

std::string install(const std::string &built, const std::string &out)
{
    std::string tmp = out + ".XXXXXX";
    std::vector<char> buf(tmp.begin(), tmp.end());
    buf.push_back('\0');
    const int fd = mkstemp(buf.data());
    if (fd < 0)
        return tmp + ": " + strerror(errno);
    close(fd);
    tmp = buf.data();
    std::error_code ec;
    std::string err;
    if (!fs::copy_file(built, tmp, fs::copy_options::overwrite_existing, ec))
        err = tmp + ": " + ec.message();
    else if (fs::permissions(tmp, fs::status(built, ec).permissions(), ec); ec)
        err = tmp + ": " + ec.message();
    else if (rename(tmp.c_str(), out.c_str()) != 0)
        err = out + ": " + strerror(errno);
    if (!err.empty())
        fs::remove(tmp, ec);
    return err;
}
