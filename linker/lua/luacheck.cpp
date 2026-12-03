#include "luacheck.hpp"
#include "luacpputils.hpp"
#include "linkstub_cache.hpp"

#include <climits>
#include <cstring>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

namespace linkpy::lua {

namespace {

// Arguments: module/function pairs. Returns one row per pair, in order,
// {"ok", file, line} (file "" when not on disk) or {"missing", why}; the
// search path templates; and, when nothing is missing, what the check cache
// stats on the next start, or false when that cannot be told: for each module
// the check loaded, {"file", where it was found} and {"dir", the directory
// of each template tried before}, as package.searchpath finds it. Run under
// lua_pcall, so a Lua error ends the check, not the process.
const char CHECK_CHUNK[] = R"(local args = {...}
pcall(io.output, "/dev/null")
print = function() end
local function field(s)
    return (tostring(s):gsub("[\t\n]+", " "))
end
local before = {}
for name in pairs(package.loaded) do
    before[name] = true
end
local found, missing = {}, false
for i = 1, #args, 2 do
    local module, name = args[i], args[i + 1]
    local ok, m = true, package.loaded[module]
    if not m then
        ok, m = pcall(require, module)
    end
    if not ok then
        found[#found + 1] = {"missing", "cannot load module " .. module .. ": " .. field(m)}
        missing = true
    else
        local got, f = pcall(function()
            if type(m) == "table" then return m[name] end
            return _G[name]
        end)
        if not got or f == nil then
            found[#found + 1] = {"missing", "module " .. module .. " has no function " .. name}
            missing = true
        elseif type(f) ~= "function" then
            found[#found + 1] = {"missing", module .. "." .. name .. " is not a function"}
            missing = true
        else
            local info = debug.getinfo(f, "S")
            local file, line = "", 0
            if info.source:sub(1, 1) == "@" and info.linedefined > 0 then
                file, line = info.source:sub(2), info.linedefined
            end
            found[#found + 1] = {"ok", file, tostring(line)}
        end
    end
end
local templates = package.path .. ";" .. package.cpath
local path = {}
for t in templates:gmatch("[^;]+") do
    path[#path + 1] = t
end
local deps = {}
local seen = {}
local function add(kind, p)
    if p:find("[\t\n]") then
        deps = false
    elseif not seen[kind .. p] then
        seen[kind .. p] = true
        deps[#deps + 1] = {kind, p}
    end
end
for name in pairs(package.loaded) do
    if missing or not deps then
        break
    end
    if not before[name] then
        if package.preload[name] then
            deps = false
            break
        end
        local sub = name:gsub("%.", "/"):gsub("%%", "%%%%")
        local file
        for t in templates:gmatch("[^;]+") do
            local c = t:gsub("%?", sub)
            local f = io.open(c, "r")
            if f then
                f:close()
                file = c
                break
            end
            add("dir", c:match("^(.*)/[^/]*$") or ".")
        end
        if not file then
            deps = false  -- found by none of the templates
            break
        end
        add("file", file)
    end
end
return found, path, not missing and deps
)";

// Field `i` of the row table at `idx`, "" when it is not a string.
std::string row_field(lua_State *L, int idx, int i)
{
    lua_rawgeti(L, idx, i);
    const char *s = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    std::string v = s;
    lua_pop(L, 1);
    return v;
}

// fun is found, defined in `file` at `line` when that is a file on disk: the
// path absolute (the linkstub is compiled in its own directory).
void mark_found(FunLinkEntry &fun, const std::string &file, const std::string &line)
{
    fun.is_loaded = true;
    long long n = 0;
    std::error_code ec;
    if (file.empty() || !check::parse_int(line, n) || n <= 0 || n > INT_MAX
        || !std::filesystem::is_regular_file(file, ec))
        return;
    const std::filesystem::path abs = std::filesystem::absolute(file, ec);
    if (ec)
        return;
    fun.source_file = abs.lexically_normal().string();
    fun.source_line = static_cast<int>(n);
}

// package[field] of the state, "" when it is not a string.
std::string package_field(lua_State *L, const char *field)
{
    lua_getglobal(L, "package");
    std::string v;
    if (lua_istable(L, -1) && lua_getfield(L, -1, field) == LUA_TSTRING)
        v = lua_tostring(L, -1);
    lua_settop(L, 0);
    return v;
}

// The check cache key: the Lua release, the check, the search path the state
// ended up with (the defaults and LUA_PATH/LUA_CPATH), the working directory
// its relative templates start from, and what is checked.
std::string cache_key(lua_State *L, const std::vector<FunLinkEntry> &linkmap)
{
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof cwd) == nullptr)
        return "";
    std::vector<std::string> m;
    m.push_back("linkpy-lua-check-cache-1");
    m.push_back(LUA_RELEASE);
    m.push_back(CHECK_CHUNK);
    m.push_back("path:" + package_field(L, "path"));
    m.push_back("cpath:" + package_field(L, "cpath"));
    m.push_back(std::string("cwd:") + cwd);
    for (const auto &entry : linkmap)
        m.push_back("fn:" + entry.module_name + "." + entry.name);
    return linkstub_cache_key(m);
}

// The record of a passing check whose dependencies are the rows of the table
// on the stack top, or "" when one of them does not stat.
std::string record_of(lua_State *L, const std::vector<FunLinkEntry> &linkmap)
{
    std::string record = std::string(check::RECORD_HEADER) + "\n";
    for (const auto &entry : linkmap)
    {
        if (entry.source_file.find_first_of("\t\n") != std::string::npos)
            return "";
        record += "ok\t" + entry.source_file + "\t" + std::to_string(entry.source_line) + "\n";
    }
    const int deps = lua_gettop(L);
    for (lua_Integer i = 1; lua_rawgeti(L, deps, i) == LUA_TTABLE; i++)
    {
        const int row = lua_gettop(L);
        const std::string kind = row_field(L, row, 1), path = row_field(L, row, 2);
        lua_pop(L, 1);
        struct stat st;
        if (kind == "file")
        {
            if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
                return "";
            record += "file\t" + path + "\t" + std::to_string(st.st_size) + "\t"
                      + std::to_string(check::mtime_ns(st)) + "\n";
        }
        else if (kind == "dir")
            record += "dir\t" + path + "\t"
                      + std::to_string(stat(path.c_str(), &st) != 0 ? -1 : check::mtime_ns(st)) + "\n";
        else
            return "";
    }
    lua_pop(L, 1);
    return record;
}

} // namespace

check::CheckReport check_functions(std::vector<FunLinkEntry> &linkmap,
                                   const std::string &init_dir)
{
    check::CheckReport report;
    lua_State *L = new_state(linkpy_getenv);
    if (L == nullptr)
    {
        report.errors = "linkpy: cannot create a Lua state for the check\n";
        return report;
    }
    if (!init_dir.empty())
        add_module_dir(L, init_dir.c_str());
    const char *use_cache = linkpy_getenv("LINKPY_CHECK_CACHE");
    const std::string key = (use_cache == nullptr || std::strcmp(use_cache, "0") != 0)
                                && !linkstub_cache_dir().empty()
                                ? cache_key(L, linkmap)
                                : "";
    if (!key.empty() && check::replay(check_cache_lookup(key), linkmap))
    {
        lua_close(L);
        report.complete = true;
        return report;
    }

    const int n = static_cast<int>(linkmap.size());
    if (luaL_loadbufferx(L, CHECK_CHUNK, sizeof CHECK_CHUNK - 1, "=linkpy check", "t") != LUA_OK
        || !lua_checkstack(L, 2 * n))
    {
        report.errors = "linkpy: cannot load the Lua check\n";
        lua_close(L);
        return report;
    }
    for (const auto &entry : linkmap)
    {
        lua_pushstring(L, entry.module_name.c_str());
        lua_pushstring(L, entry.name.c_str());
    }
    if (lua_pcall(L, 2 * n, 3, 0) != LUA_OK)
    {
        const char *msg = lua_tostring(L, -1);
        report.errors = std::string("linkpy: the Lua check failed: ") + (msg ? msg : "?") + "\n";
        lua_close(L);
        return report;
    }
    // [found, path, deps]
    lua_rotate(L, 1, -1);
    // [path, deps, found]
    int i = 0;
    if (lua_istable(L, -1))
        for (; i < n && lua_rawgeti(L, -1, i + 1) == LUA_TTABLE; i++)
        {
            const int row = lua_gettop(L);
            const std::string kind = row_field(L, row, 1);
            if (kind == "ok")
                mark_found(linkmap[i], row_field(L, row, 2), row_field(L, row, 3));
            else
                report.missing.emplace_back(i, row_field(L, row, 2));
            lua_pop(L, 1);
        }
    report.complete = i == n;
    lua_settop(L, 2);
    // [path, deps]
    std::string record;
    if (report.complete && report.missing.empty() && lua_istable(L, -1))
        record = record_of(L, linkmap);
    lua_settop(L, 1);
    if (lua_istable(L, -1))
        for (lua_Integer t = 1; lua_rawgeti(L, 1, t) == LUA_TSTRING; t++)
        {
            report.search_path.push_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    lua_close(L);
    // Only a pass is stored: a failure is checked again on every start.
    if (!key.empty() && !record.empty())
        check_cache_store(key, record);
    return report;
}

} // namespace linkpy::lua
