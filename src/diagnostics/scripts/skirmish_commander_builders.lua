-- The upgrades of the commander: every builder for one, with the first condition that fails, and
-- whether the scripts have registered the group of builders ACUUpgrades at all.
local tools = __osc_skirmish

local function in_pool(brain)
    local pool = brain:GetPlatoonUniquelyNamed('ArmyPool')
    for _, unit in pairs(pool and pool:GetPlatoonUnits() or {}) do
        if unit and not unit.Dead and EntityCategoryContains(categories.COMMAND, unit) then
            return true
        end
    end
    return false
end

-- Asked anew, because stored answers can be old.
local function refusal(brain, builder)
    local known = brain.ConditionsMonitor and brain.ConditionsMonitor.ResultTable
    for _, key in pairs(known and builder.BuilderConditions or {}) do
        local condition = known[key]
        if condition and not condition:GetStatus(false) then
            local values = condition.FunctionData or {}
            local words = {}
            for i = 1, math.min(4, table.getn(values)) do
                table.insert(words, tostring(values[i]))
            end
            return (condition.FunctionName or '?') .. '(' .. table.concat(words, ',') .. ')'
        end
    end
    return '-()'
end

local function describe(brain, manager, builder)
    local reason = refusal(brain, builder)
    local free = '?'
    if builder.CheckInstanceCount then
        local ok, answer = pcall(builder.CheckInstanceCount, builder)
        free = ok and tostring(answer) or 'ERR'
    end
    return string.format('%s|m=%s|pri=%s|st=%s|inst=%s|blk=%s', tostring(builder.BuilderName),
        tostring(manager), tostring(builder.Priority), tostring(builder.BuilderStatus), free, reason)
end

local function is_upgrade(builder)
    return builder.BuilderName and string.find(builder.BuilderName, 'CDR Upgrade')
        or builder.BuilderData and builder.BuilderData.Enhancement
end

-- The builders of a list by name, "a;b".
local function names(builders)
    local words = {}
    for _, builder in pairs(builders) do
        table.insert(words, tostring(builder and builder.BuilderName or builder))
    end
    return table.concat(words, ';')
end

local function describe_group(group)
    if not group then
        return 'NO-GLOBAL'
    end
    local count = 0
    for _, name in pairs(group) do
        if type(name) == 'string' and string.find(name, 'CDR Upgrade') then
            count = count + 1
        end
    end
    local function priority(name)
        local builder = Builders and Builders[name]
        return builder and tostring(builder.Priority) or 'NIL'
    end
    return string.format('type=%s cdrBuilders=%d builderAdvEngPods=%s builderAdvEngi=%s',
        tostring(group.BuildersType), count, priority('UEF CDR Upgrade AdvEng - Pods'),
        priority('UEF CDR Upgrade Adv Engi'))
end

-- Adds the group once more, as AddBuilderTable does, to a manager that nobody uses. The conditions are
-- shared with the real one, which has them already.
local function add_again(manager, group)
    local copy = setmetatable({BuilderData = {Any = {Builders = {}, NeedSort = false}}}, {__index = manager})
    local function list(label)
        local builders = copy.BuilderData['Any'].Builders
        return label, table.getn(builders), names(builders)
    end
    local added, text = pcall(function()
        for key, name in pairs(group) do
            local builder = key ~= 'BuildersType' and key ~= 'BuilderGroupName' and type(name) == 'string'
                and Builders and Builders[name]
            if builder then
                copy:AddBuilder(builder, 'TEST')
            end
        end
        return string.format('%s=%d names=%s', list('added'))
    end)
    if not added then
        return 'RAISED: ' .. tostring(text) .. ' | NO-PFM'
    end
    -- Vanilla's SortBuilderList drops builders with a priority of 0, FAF's keeps them.
    local sorted, after = pcall(function()
        copy:SortBuilderList('Any')
        return string.format('%s=%d %s', list('afterSort'))
    end)
    return text .. ' | ' .. (sorted and after or 'RAISED: ' .. tostring(after))
end

local function describe_setup(brain)
    local setup = ScenarioInfo.ArmySetup and brain.Name and ScenarioInfo.ArmySetup[brain.Name]
    if not setup then
        return 'NO-SETUP'
    end
    return string.format('%s: %s %s', tostring(brain.Name), tostring(setup.AIPersonality), tostring(setup.AIBase))
end

return function(army)
    local brain = ArmyBrains[army]
    if not brain.BuilderManagers then
        return ''
    end
    local commanders = table.getn(brain:GetListOfUnits(categories.COMMAND, false) or {})
    local pooled, managed = in_pool(brain), false
    for _, base in ipairs(tools.bases(brain)) do
        managed = managed or tools.manages_commander(base.managers)
    end
    local parts = {}
    for _, found in ipairs(tools.managers(brain)) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            if is_upgrade(builder) then
                table.insert(parts, describe(brain, found.name, builder))
            end
        end
    end
    table.insert(parts, string.format('(acuAlive=%d acuInPool=%s acuInEngMgr=%s)', commanders,
        tostring(pooled), tostring(managed)))

    local group = BuilderGroups and BuilderGroups['ACUUpgrades']
    local main = brain.BuilderManagers.MAIN
    local platoons = main and main.PlatoonFormManager
    local any = platoons and platoons.BuilderData and platoons.BuilderData['Any']
    local handles = main and main.BuilderHandles and main.BuilderHandles['ACUUpgrades']
    table.insert(parts, string.format('(group=%s setup=%s pfm@MAIN=%d firstGroupEntry=%s replay=%s handles=%s)',
        describe_group(group), describe_setup(brain), any and any.Builders and table.getn(any.Builders) or 0,
        tostring(group and group[1] or 'nil'), platoons and group and add_again(platoons, group) or 'NO-RUN',
        handles and string.format('n=%d %s', table.getn(handles), names(handles)) or 'NO-HANDLE'))
    return table.concat(parts, ' | ')
end
