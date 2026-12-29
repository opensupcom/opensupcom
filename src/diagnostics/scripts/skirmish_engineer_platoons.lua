-- Which plan each engineer's platoon follows. One whose platoon is gone, without the scripts
-- knowing, never gets work again.
return function(army)
    local brain = ArmyBrains[army]
    local with, gone, none = 0, 0, 0
    local plans = {}
    for _, unit in ipairs(brain:GetListOfUnits(categories.ENGINEER, false) or {}) do
        local platoon = unit.PlatoonHandle
        if not platoon then
            none = none + 1
        elseif brain:PlatoonExists(platoon) then
            with = with + 1
            local plan = platoon.PlanName or platoon.BuilderName or '?'
            if platoon == brain:GetPlatoonUniquelyNamed('ArmyPool') then
                plan = 'ARMYPOOL'
            elseif plan == '' then
                plan = '<noplan>'
            end
            plans[plan] = (plans[plan] or 0) + 1
        else
            gone = gone + 1
        end
    end
    local words = {}
    for plan, count in pairs(plans) do
        table.insert(words, count .. 'x' .. plan)
    end
    table.sort(words)
    return string.format('engInLivePlatoon=%d ORPHANED(handle to dead platoon)=%d noHandle=%d | %s',
        with, gone, none, table.concat(words, ' '))
end
