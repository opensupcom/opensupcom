-- For the log: the Army of the first forty units and what brain that is. With `count_them` each
-- unit is also counted by its brain, as the scripts do it, and the line says whether that raised.
return function(count_them)
    local lines, units = {}, 0
    for id = 1, 40000 do
        local entity = GetEntityById(id)
        if not entity then break end
        if type(entity) == 'table' and entity.Army ~= nil and entity.Dead == nil then
            units = units + 1
            local army, line = tostring(entity.Army), nil
            if count_them then
                local ok, why = pcall(function()
                    local brain = ArmyBrains[entity.Army]
                    if not brain then error('no brain') end
                    brain:AddUnitStat(entity.UnitId or 'x', 'built', 1)
                end)
                line = 'built-stat=' .. (ok and 'OK' or 'ERR ' .. tostring(why))
            else
                local brain = ArmyBrains[entity.Army]
                line = '-> ArmyBrains[' .. army .. '] t=' .. type(brain)
                    .. ' AddUnitStat=' .. (brain and type(brain.AddUnitStat) or '-')
            end
            if units <= 40 then
                table.insert(lines, 'ent ' .. id .. ' Army=' .. army .. ' ' .. line)
            end
        end
    end
    table.insert(lines, (count_them and 'replayed=' or 'count=') .. units)
    return table.concat(lines, '\n')
end
