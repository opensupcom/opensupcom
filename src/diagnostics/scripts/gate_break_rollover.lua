-- Makes OnRolloverEvent of the gunship's button raise an error.
local button
for _, entry in import('/lua/ui/game/construction.lua').controls.choices.Items do
    if entry.Data and entry.Data.id == 'uea0305' then button = entry end
end
assert(button, 'uea0305 button vanished between probes')
rawset(_G, '__bc_real_rollover', button.OnRolloverEvent)
button.OnRolloverEvent = function()
    error('injected rollover raise')
end
