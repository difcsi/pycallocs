-- The header declares divide(); this module never defines it.

local M = {}

---@param a integer
---@param b integer
---@return integer
function M.multiply(a, b)
    return a * b
end

return M
