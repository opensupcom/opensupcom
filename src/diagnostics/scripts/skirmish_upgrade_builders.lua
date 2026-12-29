-- What an AI has for upgrading its commander: living commanders, whether a manager has one, the group
-- ACUUpgrades (its type and size, and how many builders a base got from it), and the builders in the
-- managers, with those of priority 0 and those of 1000 and more.
local tools = __osc_skirmish

return function(army)
    local brain = ArmyBrains[army]
    local commanders = table.getn(brain:GetListOfUnits(categories.COMMAND, false) or {})
    local managed, handles = false, 0
    for _, base in ipairs(tools.bases(brain)) do
        managed = managed or tools.manages_commander(base.managers)
        local got = base.managers.BuilderHandles and base.managers.BuilderHandles['ACUUpgrades']
        handles = handles + (got and table.getn(got) or 0)
    end
    local builders, never, high = 0, 0, 0
    for _, found in ipairs(tools.managers(brain)) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            if builder.BuilderName and string.find(builder.BuilderName, 'CDR Upgrade') then
                builders = builders + 1
                local priority = builder.Priority or -1
                if priority < 1 then never = never + 1 end
                if priority >= 1000 then high = high + 1 end
            end
        end
    end
    local group = brain.BuilderManagers and BuilderGroups and BuilderGroups['ACUUpgrades']
    return commanders, managed, group and tostring(group.BuildersType) or 'NO-GROUP',
        group and table.getn(group) or 0, handles, builders, never, high
end
