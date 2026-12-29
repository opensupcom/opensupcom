-- What the other skirmish_ files share, as the global __osc_skirmish.
local tools = {}
local memories = {}

-- A table that lasts from one report to the next.
function tools.memory(name)
    memories[name] = memories[name] or {}
    return memories[name]
end

-- The most frequent of {name = count}, as "5xthis 2xthat".
function tools.top(counts, most)
    local list = {}
    for name, count in pairs(counts) do
        table.insert(list, {count, name})
    end
    table.sort(list, function(a, b) return a[1] > b[1] end)
    local words = {}
    for i = 1, math.min(most, table.getn(list)) do
        table.insert(words, list[i][1] .. 'x' .. list[i][2])
    end
    return table.concat(words, ' ')
end

function tools.count(counts, name)
    counts[name] = (counts[name] or 0) + 1
end

-- The bases of an AI, each as {name, managers}.
function tools.bases(brain)
    local bases = {}
    for name, managers in pairs(brain.BuilderManagers or {}) do
        if type(managers) == 'table' then
            table.insert(bases, {name = name, managers = managers})
        end
    end
    return bases
end

-- Every manager that has builders, as {base, name, manager}.
function tools.managers(brain)
    local found = {}
    for _, base in ipairs(tools.bases(brain)) do
        for name, manager in pairs(base.managers) do
            if type(manager) == 'table' and manager.BuilderData then
                table.insert(found, {base = base.name, name = name, manager = manager})
            end
        end
    end
    return found
end

function tools.builders(manager)
    local found = {}
    for _, data in pairs(manager.BuilderData) do
        if type(data) == 'table' and data.Builders then
            for _, builder in pairs(data.Builders) do
                table.insert(found, builder)
            end
        end
    end
    return found
end

-- "name@p900", as the reports write a builder.
function tools.label(builder)
    return (builder.BuilderName or '?') .. '@p' .. tostring(builder.Priority)
end

-- The numbers and texts a condition is asked with: the same one is used with several.
local function arguments(condition)
    if not condition or not condition.FunctionData then
        return ''
    end
    local words = {}
    for _, value in pairs(condition.FunctionData) do
        if type(value) == 'number' then
            table.insert(words, string.format('%.2g', value))
        elseif type(value) == 'string' then
            table.insert(words, value)
        end
    end
    return '{' .. table.concat(words, ',') .. '}'
end

-- Asks all conditions of a builder, as the AI does. Returns "+Holds{1} -DoesNot{2}" and whether all hold.
function tools.ask_conditions(brain, builder)
    local monitor = brain.ConditionsMonitor
    local known = monitor.ResultTable or {}
    local words, all = {}, true
    for _, key in pairs(builder.BuilderConditions or {}) do
        local condition = known[key]
        local holds = monitor:CheckKeyedCondition(key, false)
        all = all and holds
        table.insert(words, (holds and '+' or '-')
            .. (condition and condition.FunctionName or '?') .. arguments(condition))
    end
    return table.concat(words, ' '), all
end

-- Asks until a condition does not hold, and returns its name; nil if all hold.
function tools.first_refusal(brain, builder)
    local monitor = brain.ConditionsMonitor
    local known = monitor.ResultTable or {}
    for _, key in pairs(builder.BuilderConditions or {}) do
        if not monitor:CheckKeyedCondition(key, false) then
            return known[key] and known[key].FunctionName or '?'
        end
    end
end

-- Does the builder order engineers from a factory?
function tools.orders_engineers(builder)
    local ok, template = pcall(builder.GetPlatoonTemplate, builder)
    return ok and (template == 'T1BuildEngineer' or template == 'T2BuildEngineer'
        or template == 'T3BuildEngineer')
end

-- Is a commander among the units that the base's EngineerManager looks after?
function tools.manages_commander(managers)
    local engineers = managers.EngineerManager
    for _, group in pairs(engineers and engineers.ConsumptionUnits or {}) do
        for _, unit in pairs(group and group.UnitsList or {}) do
            if unit and not unit.Dead and EntityCategoryContains(categories.COMMAND, unit) then
                return true
            end
        end
    end
    return false
end

__osc_skirmish = tools
