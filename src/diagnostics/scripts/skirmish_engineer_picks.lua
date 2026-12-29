-- Which builder every engineer would get, and why not the others. Works it out as
-- GetHighestBuilder does, without calling it.
local tools = __osc_skirmish

-- The first thing GetHighestBuilder asks: is the engineer's base still there?
local function manager_of(brain, unit)
    local manager = unit.BuilderManagerData and unit.BuilderManagerData.EngineerManager
    if not manager then
        return nil, 'NO-MGR'
    end
    local base = brain.BuilderManagers[manager.LocationType]
    if not base then
        return manager, 'DEAD-LOC:' .. tostring(manager.LocationType)
    elseif not base.EngineerManager then
        return manager, 'LOC-NO-EM:' .. tostring(manager.LocationType)
    end
    return manager, 'y'
end

-- Why the unit does not get the builder, and whether a condition is the reason; nil if it could.
local function refusal(brain, manager, builder, unit)
    if not builder.Priority or builder.Priority < 1 then
        return 'PRIORITY-0'
    end
    local ok, template = pcall(manager.GetEngineerPlatoonTemplate, manager, builder:GetPlatoonTemplate())
    local fits = ok and template and template[3] and template[3][1]
    if not fits or not EntityCategoryContains(fits, unit) then
        return 'TEMPLATE-CAT'
    end
    if not builder:CheckInstanceCount() then
        return 'INSTANCE-FULL'
    end
    -- Asked anew, because the stored answer of some conditions is old. The same call as the AI
    -- makes, at most once a second.
    local condition = tools.first_refusal(brain, builder)
    if condition then
        return condition, true
    end
    -- IsPlattonBuildDelayed changes something, so its field is read instead.
    local delay = builder.DelayEqualBuildPlattons
    local delays = brain.DelayEqualBuildPlattons
    local over = delay and delays and delays[delay[1]]
    if over and over >= GetGameTimeSeconds() then
        return 'DELAYED'
    end
end

local function is_for_power(builder)
    local name = builder.BuilderName
    return name and (string.find(name, 'Power') or string.find(name, 'Energy'))
end

-- Those of TECH2 first, because most builders are not for TECH1.
local function engineers(brain)
    local list = {}
    for _, kind in ipairs({categories.ENGINEER * categories.TECH2, categories.ENGINEER - categories.TECH2}) do
        for _, unit in ipairs(brain:GetListOfUnits(kind, false) or {}) do
            table.insert(list, unit)
        end
    end
    return list
end

return function(army)
    local brain = ArmyBrains[army]
    if not brain.BuilderManagers or not brain.ConditionsMonitor then
        return ''
    end
    local higher = categories.ENGINEER * (categories.TECH2 + categories.TECH3)
    local count, without = 0, 0
    local managers, picks, conditions = {}, {}, {}
    local power, power_open, power_refusals, power_refusals_higher = 0, 0, {}, {}

    for _, unit in ipairs(engineers(brain)) do
        if not unit.Dead then
            count = count + 1
            local manager, state = manager_of(brain, unit)
            tools.count(managers, state)
            local best, refused = nil, {}
            local data = manager and manager.BuilderData and manager.BuilderData['Any']
            for _, builder in pairs(data and data.Builders or {}) do
                local reason, by_condition = refusal(brain, manager, builder, unit)
                if by_condition then
                    tools.count(refused, reason)
                elseif not reason and (not best or builder.Priority > best.Priority) then
                    best = builder
                end
                if is_for_power(builder) then
                    power = power + 1
                    if reason then
                        tools.count(power_refusals, reason)
                        if EntityCategoryContains(higher, unit) then
                            tools.count(power_refusals_higher, (builder.BuilderName or '?') .. '=' .. reason)
                        end
                    else
                        power_open = power_open + 1
                    end
                end
            end
            if not best then
                without = without + 1
            end
            tools.count(picks, best and tools.label(best) or 'NONE')
            for name, times in pairs(refused) do
                conditions[name] = (conditions[name] or 0) + times
            end
        end
    end
    return string.format('engineers=%d noPick=%d | mgr: %s | wouldPick: %s | rejects: %s'
        .. ' | POWER pairs=%d eligible=%d blocked: %s | T2+eng vs power: %s',
        count, without, tools.top(managers, 3), tools.top(picks, 5), tools.top(conditions, 5),
        power, power_open, tools.top(power_refusals, 5), tools.top(power_refusals_higher, 6))
end
