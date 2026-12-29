-- What the AI could build and what keeps it from that: the first condition that failed for each
-- builder. By what the scripts have worked out already, so nothing is changed.
local tools = __osc_skirmish

local function refusal(brain, builder)
    local known = brain.ConditionsMonitor.ResultTable or {}
    for _, key in pairs(builder.BuilderConditions or {}) do
        local condition = known[key]
        if condition and not condition.Status then
            return condition.FunctionName or '?'
        end
    end
end

return function(army)
    local brain = ArmyBrains[army]
    local all, eligible, ready = 0, 0, 0
    local refusals, by_manager = {}, {}
    for _, found in ipairs(brain.ConditionsMonitor and tools.managers(brain) or {}) do
        local counts = by_manager[found.name] or {all = 0, eligible = 0, ready = 0}
        by_manager[found.name] = counts
        for _, builder in ipairs(tools.builders(found.manager)) do
            all, counts.all = all + 1, counts.all + 1
            if builder.Priority and builder.Priority >= 1 then
                eligible, counts.eligible = eligible + 1, counts.eligible + 1
                local reason = refusal(brain, builder)
                if reason then
                    tools.count(refusals, reason)
                else
                    ready, counts.ready = ready + 1, counts.ready + 1
                end
            end
        end
    end
    local managers = {}
    for name, counts in pairs(by_manager) do
        table.insert(managers, name .. ' ' .. counts.all .. '/' .. counts.eligible .. '/' .. counts.ready)
    end
    table.sort(managers)
    return string.format('all=%d pri=%d ready=%d | %s | blocked: %s',
        all, eligible, ready, table.concat(managers, ', '), tools.top(refusals, 6))
end
