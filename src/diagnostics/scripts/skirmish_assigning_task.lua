-- For each manager whether AssigningTask is set, and for how long: if a thread dies in between it
-- stays set, and no engineer gets work any more. And how many engineers the managers believe to have,
-- against those that are there.
local tools = __osc_skirmish

return function(army, tick)
    local brain = ArmyBrains[army]
    local since = tools.memory('assigning since')
    local managers, assigning, longest, stuck, counted = 0, 0, 0, '', 0
    for _, base in ipairs(tools.bases(brain)) do
        local manager = base.managers.EngineerManager
        if manager then
            managers = managers + 1
            if manager.AssigningTask then
                assigning = assigning + 1
                since[base.name] = since[base.name] or tick
                local age = tick - since[base.name]
                longest = math.max(longest, age)
                stuck = stuck .. string.format('[%s stuck=%d] ', tostring(base.name), age)
            else
                since[base.name] = nil
            end
            if manager.GetNumCategoryUnits then
                counted = counted + (manager:GetNumCategoryUnits('Engineers', categories.ALLUNITS) or 0)
            end
        end
    end
    local alive = 0
    for _, unit in pairs(brain:GetListOfUnits(categories.ENGINEER, false)) do
        if not unit:BeenDestroyed() then
            alive = alive + 1
        end
    end
    return string.format('engMgrs=%d assigningTrue=%d maxHeldTicks=%d mgrEngCount=%d liveEng=%d leak=%d %s',
        managers, assigning, longest, counted, alive, counted - alive, stuck)
end
