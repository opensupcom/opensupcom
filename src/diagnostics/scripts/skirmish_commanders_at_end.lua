-- Each commander of an army, and whether it has the upgrade AdvancedEngineering.
return function(army)
    local words = {}
    for _, unit in pairs(ArmyBrains[army]:GetListOfUnits(categories.COMMAND, false) or {}) do
        if not unit:BeenDestroyed() then
            local ok, has = pcall(unit.HasEnhancement, unit, 'AdvancedEngineering')
            table.insert(words, string.format('%s advEng=%s',
                tostring(unit:GetBlueprint().BlueprintId or unit.EntityId or '?'), tostring(ok and has == true)))
        end
    end
    return table.concat(words, ' ; ')
end
