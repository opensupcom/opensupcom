-- FAF's own conditions for upgrading a mass extractor. The first counts builders that say 'Building':
-- if one is stuck the AI never gets to TECH2.
return function(army)
    local brain = ArmyBrains[army]
    local units = import('/lua/editor/UnitCountBuildConditions.lua')
    local economy = import('/lua/editor/EconomyBuildConditions.lua')
    local instant = import('/lua/editor/InstantBuildConditions.lua')
    local misc = import('/lua/editor/MiscBuildConditions.lua')
    local function holds(condition, a, b)
        local ok, answer = pcall(condition, brain, a, b)
        return ok and tostring(answer) or 'ERR'
    end

    local being_built = units.HaveLessThanUnitsInCategoryBeingBuilt(brain, 1, categories.MASSEXTRACTION)
    local building, examples = 0, ''
    for _, unit in pairs(brain:GetListOfUnits(categories.CONSTRUCTION, false)) do
        if not unit:BeenDestroyed() and unit:IsUnitState('Building') then
            building = building + 1
            if building <= 4 then
                local target = unit.UnitBeingBuilt
                examples = examples .. string.format('[%s ubb=%s frac=%s dead=%s] ',
                    tostring(unit:GetBlueprint().BlueprintId),
                    target and tostring(target:GetBlueprint().BlueprintId) or 'NIL',
                    target and string.format('%.2f', target:GetFractionComplete()) or '-',
                    target and tostring(target.Dead) or '-')
            end
        end
    end
    return string.format('mexUpgradeCond: beingBuilt=%s econIncomeOverTime=%s econEffCombined=%s'
        .. ' notLowPower=%s gameTime480=%s | buildersBuilding=%d %s', tostring(being_built),
        holds(economy.GreaterThanEconIncomeOverTime, 2.4, 20),
        holds(economy.GreaterThanEconEfficiencyCombined, 0.9, 1.2),
        holds(instant.BrainNotLowPowerMode),
        holds(misc.GreaterThanGameTime, 480), building, examples)
end
