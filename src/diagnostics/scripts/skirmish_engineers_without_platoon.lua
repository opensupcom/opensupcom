-- For how long engineers have been in no platoon, not even the pool. A short while is nothing unusual.
local tools = __osc_skirmish

local TWO_MINUTES = 1200

return function(army, tick)
    local brain = ArmyBrains[army]
    local since = tools.memory('without platoon since')
    local pool = brain:GetPlatoonUniquelyNamed('ArmyPool')
    local in_platoon = {}
    local function note(platoon)
        for _, unit in pairs(platoon:GetPlatoonUnits() or {}) do
            if unit then
                in_platoon[unit:GetEntityId()] = true
            end
        end
    end
    for _, platoon in pairs(brain:GetPlatoonsList() or {}) do
        note(platoon)
    end
    if pool then
        note(pool)
    end
    local without, stuck, longest = 0, 0, 0
    for _, unit in pairs(brain:GetListOfUnits(categories.ENGINEER, false)) do
        if not unit:BeenDestroyed() then
            local id = unit:GetEntityId()
            if in_platoon[id] then
                since[id] = nil
            else
                without = without + 1
                since[id] = since[id] or tick
                local age = tick - since[id]
                longest = math.max(longest, age)
                if age >= TWO_MINUTES then
                    stuck = stuck + 1
                end
            end
        end
    end
    return string.format('orphaned=%d stuck2min=%d maxOrphanAge=%d poolExists=%s', without, stuck, longest,
        tostring(pool ~= nil))
end
