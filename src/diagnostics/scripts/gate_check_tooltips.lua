-- Shows the tooltip of every unit that some unit can build, as for a click by this one. Returns "shown ", or
-- how few there were, and the errors of the first five that failed.
return function(id)
    local offered = {}
    for _, builder in __blueprints do
        for _, text in builder.Economy.BuildableCategory or {} do
            local ran, units = pcall(function() return EntityCategoryGetUnitList(ParseEntityCategory(text)) end)
            for _, unit in ran and units or {} do offered[unit] = true end
        end
    end
    local view = import('/lua/ui/game/unitviewDetail.lua')
    local bad, shown = {}, 0
    for unit in offered do
        local ran, why = pcall(view.Show, __blueprints[unit], GetUnitById(id), unit)
        shown = shown + 1
        if not ran then table.insert(bad, unit .. ': ' .. tostring(why)) end
    end
    view.Hide()
    table.sort(bad)
    return (shown > 150 and 'shown ' or 'only ' .. shown .. ' ') ..
        table.concat(bad, '; ', 1, math.min(5, table.getn(bad)))
end
