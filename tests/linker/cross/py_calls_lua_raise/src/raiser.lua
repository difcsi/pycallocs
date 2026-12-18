-- An odd n raises; the host catches it and calls again.

local M = {}

---@param n integer
---@return integer
function M.halve(n)
    if n % 2 ~= 0 then
        error("boom")
    end
    return n // 2
end

return M
