local M = {}

local CHUNK = 65536

local BODIES = { [0] = "", [100] = string.rep("X", 100), [CHUNK] = string.rep("X", CHUNK) }
local HEADERS = "Content-Length\0" .. CHUNK .. "\0"

function M.take(req, c)
    return c.len
end

function M.give(req, n)
    local data = BODIES[n]
    return { data = data, len = #data }
end

function M.ask(req, m)
    return { kind = 1, status = 200, origin = { x = 3, y = 4 },
             headers_len = #HEADERS, headers = HEADERS }
end

return M
