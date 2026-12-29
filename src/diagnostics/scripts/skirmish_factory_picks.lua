-- What each factory would build next, and which builders for engineers are still open.
local tools = __osc_skirmish

-- How many engineers were seen in factories so far. Not all are caught.
local function engineers_ordered(brain, army)
    local seen = tools.memory('engineers in factories of ' .. army)
    for _, factory in pairs(brain:GetListOfUnits(categories.FACTORY, false)) do
        local unit = not factory:BeenDestroyed() and factory:IsUnitState('Building') and factory.UnitBeingBuilt
        if unit and not unit.Dead and EntityCategoryContains(categories.ENGINEER, unit) then
            seen[unit:GetEntityId()] = true
        end
    end
    local count = 0
    for _ in pairs(seen) do
        count = count + 1
    end
    return count
end

local function open_engineer_builders(brain)
    local words = {}
    for _, found in ipairs(tools.managers(brain)) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            if tools.orders_engineers(builder) then
                local conditions, all_hold = tools.ask_conditions(brain, builder)
                if all_hold then
                    table.insert(words, string.format('[%s@%s p=%s %s]', tostring(builder.BuilderName),
                        tostring(found.base), tostring(builder.Priority), conditions))
                end
            end
        end
    end
    return table.concat(words, ' ')
end

-- FAF does not keep which builder a factory got, so this works it out as GetHighestBuilder does, with
-- BuilderParamCheck, which changes nothing.
local function pick(brain, factory)
    local data = not factory:BeenDestroyed() and factory.BuilderManagerData
    local manager = data and data.FactoryBuildManager
    local builders = manager and manager.BuilderData and data.BuilderType
        and manager.BuilderData[data.BuilderType]
    if not builders then
        return false
    end
    local best, highest = nil, -1
    for _, builder in pairs(builders.Builders) do
        if builder.Priority and builder.Priority >= 1 and builder.Priority > highest then
            local ok, can_build = pcall(manager.BuilderParamCheck, manager, builder, {factory})
            if ok and can_build and not tools.first_refusal(brain, builder) then
                best, highest = builder, builder.Priority
            end
        end
    end
    return true, best
end

local function factory_picks(brain)
    local picks, for_engineers = {}, 0
    for _, factory in pairs(brain:GetListOfUnits(categories.FACTORY, false)) do
        local managed, best = pick(brain, factory)
        if managed then
            tools.count(picks, best and tools.label(best) or 'NONE')
            if best and tools.orders_engineers(best) then
                for_engineers = for_engineers + 1
            end
        end
    end
    local list = tools.top(picks, 5)
    return (list ~= '' and list .. ' ' or '') .. '(factoriesWhoseTopPickIsAnEngineer=' .. for_engineers .. ')'
end

return function(army)
    local brain = ArmyBrains[army]
    local ordered = engineers_ordered(brain, army)
    local open, picks = '', ''
    if brain.BuilderManagers and brain.ConditionsMonitor then
        open = open_engineer_builders(brain)
        picks = factory_picks(brain)
    end
    return string.format('ordersSeen=%d (NO-PLATOON is expected: FAF discards the builder link)'
        .. ' | factory PICK: %s | STILL-OPEN engineer builders: %s', ordered, picks, open)
end
