#include "luacheck.hpp"
#include "luacpputils.hpp"
#include "linkstub_cache.hpp"

#include <climits>
#include <filesystem>
#include <string>

namespace linkpy::lua {

namespace {

// Arguments: module/function pairs. Returns one row per pair, in order,
// {"ok", file, line} (file "" when not on disk) or {"missing", why}, then
// the search path templates. Run under lua_pcall, so a Lua error ends the
// check, not the process.
const char CHECK_CHUNK[] = R"(local args = {...}
pcall(io.output, "/dev/null")
print = function() end
local function field(s)
    return (tostring(s):gsub("[\t\n]+", " "))
end
local found = {}
for i = 1, #args, 2 do
    local module, name = args[i], args[i + 1]
    local ok, m = true, package.loaded[module]
    if not m then
        ok, m = pcall(require, module)
    end
    if not ok then
        found[#found + 1] = {"missing", "cannot load module " .. module .. ": " .. field(m)}
    else
        local got, f = pcall(function()
            if type(m) == "table" then return m[name] end
            return _G[name]
        end)
        if not got or f == nil then
            found[#found + 1] = {"missing", "module " .. module .. " has no function " .. name}
        elseif type(f) ~= "function" then
            found[#found + 1] = {"missing", module .. "." .. name .. " is not a function"}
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
local path = {}
for t in (package.path .. ";" .. package.cpath):gmatch("[^;]+") do
    path[#path + 1] = t
end
return found, path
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

} // namespace

check::CheckReport check_functions(std::vector<FunLinkEntry> &linkmap)
{
    check::CheckReport report;
    lua_State *L = new_state(linkpy_getenv);
    if (L == nullptr)
    {
        report.errors = "linkpy: cannot create a Lua state for the check\n";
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
    if (lua_pcall(L, 2 * n, 2, 0) != LUA_OK)
    {
        const char *msg = lua_tostring(L, -1);
        report.errors = std::string("linkpy: the Lua check failed: ") + (msg ? msg : "?") + "\n";
        lua_close(L);
        return report;
    }
    // [found, path]
    if (lua_istable(L, -1))
    {
        for (lua_Integer i = 1; lua_rawgeti(L, -1, i) == LUA_TSTRING; i++)
        {
            report.search_path.push_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // what ended the list
    }
    lua_pop(L, 1);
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
    lua_close(L);
    return report;
}

} // namespace linkpy::lua
