-- Each call must see the module as it is at that moment: a function reassigned
-- in the module's table, and a module replaced in package.loaded.

local M = {}

function M.value()
    return 1
end

function M.rebind()
    M.value = function() return 2 end
end

function M.replace()
    -- A fresh module table under the same name, as a test harness might install.
    package.loaded["mytest"] = { value = function() return 3 end,
                                 rebind = M.rebind, replace = M.replace }
end

return M
