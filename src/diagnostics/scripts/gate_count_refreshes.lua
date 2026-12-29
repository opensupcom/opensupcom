-- Counts the calls of RefreshUI, which FAF's construction panel has.
local construction = import('/lua/ui/game/construction.lua')
local shipped = construction.RefreshUI
if type(shipped) ~= 'function' then
    rawset(_G, '__bc_refresh_missing', true)
    return
end
rawset(_G, '__bc_refresh_calls', 0)
construction.RefreshUI = function()
    rawset(_G, '__bc_refresh_calls', rawget(_G, '__bc_refresh_calls') + 1)
    return shipped()
end
