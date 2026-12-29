-- Whether FAF's CreateTimer is there and can be started and stopped: what it is, whether it works, and
-- whether unitsanalyzer.lua is loaded.
local kind, works = type(rawget(_G, 'CreateTimer')), false
if kind == 'function' then
    local timer = CreateTimer()
    timer:Start('probe')
    timer:Stop('probe')
    local stats = timer:GetStats('probe')
    works = stats.calls == 1 and stats.time ~= nil
end
return kind, works, type(__modules) == 'table' and __modules['/lua/ui/lobby/unitsanalyzer.lua'] ~= nil
