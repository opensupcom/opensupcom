-- Why power is not built: the conditions of each builder for it, one by one and for each base.
-- With the numbers of engineers and power plants, for they cost the same mass.
local tools = __osc_skirmish

local SHORT = {
    ['T1 Power Engineer'] = 'T1',
    ['T1 Power Engineer - rebuild'] = 'T1reb',
    ['T2 Power Engineer'] = 'T2',
    ['T3 Power Engineer'] = 'T3',
    ['CDR T1 Power'] = 'CDR',
}

local function power_builders(brain)
    local words = {}
    for _, found in ipairs(brain.ConditionsMonitor and tools.managers(brain) or {}) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            local name = builder.BuilderName and SHORT[builder.BuilderName]
            if name then
                local conditions = tools.ask_conditions(brain, builder)
                table.insert(words, string.format('[%s@%s p=%s inst=%s %s]', name, tostring(found.base),
                    tostring(builder.Priority), tostring(builder:CheckInstanceCount()), conditions))
            end
        end
    end
    return table.concat(words, ' ')
end

-- "3/10": how many engineers a base has, and how many it may have.
local function engineers_of(managers)
    local limits = managers.BaseSettings and managers.BaseSettings.EngineerCount
    local manager = managers.EngineerManager
    local function count(kind)
        local ok, number = pcall(manager.GetNumCategoryUnits, manager, 'Engineers', kind)
        return ok and tostring(number) or '?'
    end
    local function of_limit(kind, limit)
        return count(categories.ENGINEER * kind) .. '/' .. (limits and tostring(limits[limit]) or '?')
    end
    -- TECH2 and TECH3 together as well, because some conditions ask that.
    return count(categories.ALLUNITS), string.format('(T1=%s T2=%s T3=%s T23=%s)',
        of_limit(categories.TECH1, 'Tech1'), of_limit(categories.TECH2, 'Tech2'),
        of_limit(categories.TECH3, 'Tech3'), count(categories.ENGINEER * (categories.TECH2 + categories.TECH3)))
end

local function bases(brain)
    local words = {}
    for _, base in ipairs(tools.bases(brain)) do
        local engineers = base.managers.EngineerManager
        if engineers and engineers.GetNumCategoryUnits then
            local factories = base.managers.FactoryManager
            local ok, factory_count = false, 0
            if factories and factories.GetNumCategoryFactories then
                ok, factory_count = pcall(factories.GetNumCategoryFactories, factories, categories.ALLUNITS)
            end
            local all, by_tech = engineers_of(base.managers)
            table.insert(words, string.format('%s:%s[fac=%s]%s', tostring(base.name), all,
                ok and tostring(factory_count) or '?', by_tech))
        end
    end
    table.sort(words)
    return table.concat(words, ' ')
end

return function(army)
    local brain = ArmyBrains[army]
    local builders = power_builders(brain)
    local function count(kind)
        return table.getn(brain:GetListOfUnits(kind, false) or {})
    end
    return string.format('T2eng=%d T3eng=%d | pgen T1=%d T2=%d T3=%d mex=%d fac=%d | engAtLoc %s | %s',
        count(categories.ENGINEER * categories.TECH2), count(categories.ENGINEER * categories.TECH3),
        count(categories.ENERGYPRODUCTION * categories.TECH1),
        count(categories.ENERGYPRODUCTION * categories.TECH2),
        count(categories.ENERGYPRODUCTION * categories.TECH3),
        count(categories.MASSEXTRACTION), count(categories.FACTORY), bases(brain), builders)
end
