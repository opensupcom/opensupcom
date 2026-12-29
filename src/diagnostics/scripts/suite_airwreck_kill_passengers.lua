-- Kills the passengers and says what is known of each at once.
local said = {}
for _, unit in rawget(_G, '__aw_cargo') do
    if not unit:BeenDestroyed() then
        unit:Kill()
    end
    table.insert(said, tostring(unit:BeenDestroyed()) .. '/' .. tostring(unit.Dead)
        .. '/' .. tostring(unit.killedInTransport))
end
return table.concat(said, ' ')
