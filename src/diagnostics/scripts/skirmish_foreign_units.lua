-- Units of another army in an AI's platoons: how many, and a line for the log.
return function(army)
    local brain = ArmyBrains[army]
    local index = brain:GetArmyIndex()
    local platoons, units, foreign, first = 0, 0, 0, ''
    for _, platoon in pairs(brain:GetPlatoonsList() or {}) do
        platoons = platoons + 1
        for _, unit in pairs(platoon:GetPlatoonUnits() or {}) do
            if unit and not unit:BeenDestroyed() then
                units = units + 1
                if unit:GetArmy() ~= index then
                    foreign = foreign + 1
                    if first == '' then
                        first = tostring(unit:GetBlueprint().BlueprintId) .. ' army=' .. tostring(unit:GetArmy())
                    end
                end
            end
        end
    end
    return string.format('brainIdx=%s plats=%d units=%d foreign=%d %s',
        tostring(index), platoons, units, foreign, first), foreign
end
