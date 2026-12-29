-- How many conditions the AI has registered, and the longest list of them. Should stay about the same
-- as bases are added.
local tools = __osc_skirmish

return function(army)
    local brain = ArmyBrains[army]
    local data = brain.ConditionsMonitor and brain.ConditionsMonitor.ConditionData
    if not data then
        return 'no ConditionsMonitor'
    elseif not data.TableConditions then
        return 'no TableConditions'
    end
    local files, functions, conditions, longest, longest_name = 0, 0, 0, 0, '-'
    for _, by_function in pairs(data.TableConditions) do
        files = files + 1
        for name, list in pairs(by_function) do
            functions = functions + 1
            local count = 0
            for _ in pairs(list) do
                count = count + 1
            end
            conditions = conditions + count
            if count > longest then
                longest, longest_name = count, name
            end
        end
    end
    local bases = table.getn(tools.bases(brain))
    return string.format('files=%d fns=%d conds=%d worstBucket=%d(%s) bases=%d condsPerBase=%.1f',
        files, functions, conditions, longest, tostring(longest_name), bases, conditions / math.max(bases, 1))
end
