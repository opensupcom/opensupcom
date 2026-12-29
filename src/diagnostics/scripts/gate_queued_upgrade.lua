-- How many upgrades FAF's list has for a unit, and whether the first is the one with that name.
return function(id, name)
    local queue = import('/lua/ui/notify/enhancementqueue.lua').getEnhancementQueue()[id]
    if not queue then return 'no list' end
    return table.getn(queue) .. ' ' .. tostring(queue[1] == GetUnitById(id):GetBlueprint().Enhancements[name])
end
