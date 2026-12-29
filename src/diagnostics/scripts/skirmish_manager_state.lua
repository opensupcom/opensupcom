-- Whether each EngineerManager still gives out work, and how many places of its builders are taken.
local tools = __osc_skirmish

return function(army)
    local brain = ArmyBrains[army]
    -- If a thread dies while AssigningTask is set, the manager gives no more work.
    local assigning = {}
    for _, base in ipairs(tools.bases(brain)) do
        local manager = base.managers.EngineerManager
        if manager then
            table.insert(assigning, base.name .. '=' .. (manager.AssigningTask and 'LATCHED' or 'free'))
        end
    end
    table.sort(assigning)

    -- An engineer without a thread is never asked again.
    local no_thread = 0
    for _, unit in ipairs(brain:GetListOfUnits(categories.ENGINEER, false) or {}) do
        if not unit.ForkedEngineerTask then
            no_thread = no_thread + 1
        end
    end

    -- A place is only given back when its platoon's OnDestroy runs.
    local places, taken, builders, full = 0, 0, 0, 0
    for _, found in ipairs(tools.managers(brain)) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            if builder.InstanceCount then
                builders = builders + 1
                local free = false
                for _, place in pairs(builder.InstanceCount) do
                    places = places + 1
                    if place.Status == 'Available' then
                        free = true
                    else
                        taken = taken + 1
                    end
                end
                if not free then
                    full = full + 1
                end
            end
        end
    end
    return string.format('assignLatch: %s | engNoForkedTask=%d | slots %d/%d busy, %d/%d builders SATURATED',
        table.concat(assigning, ' '), no_thread, taken, places, full, builders)
end
