local M = {}

function M.boom(x)
    error("boom " .. x)
end

function M.notint()
    return "seven"
end

function M.toobig()
    return 2^70
end

function M.negative()
    return -1
end

return M
