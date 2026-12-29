-- The manager that an engineer's thread holds can be another one than the unit's. Asks both for work
-- for a few engineers. `held_by_threads` is a list of {manager, unit}, of all armies.
local function asks_for_work(manager, unit)
    if not manager then
        return false
    end
    local ok, builder = pcall(manager.GetHighestBuilder, manager, 'Any', {unit})
    return ok and builder and true or false
end

return function(army, held_by_threads)
    local brain = ArmyBrains[army]
    local pairs_asked, both, neither, only_own, only_held = 0, 0, 0, 0, 0
    local examples = {}
    for _, pair in ipairs(held_by_threads) do
        local held, unit = pair.manager, pair.unit
        local ok, owner = pcall(unit.GetAIBrain, unit)
        if pairs_asked < 3 and not unit.Dead and ok and owner == brain then
            pairs_asked = pairs_asked + 1
            local own = unit.BuilderManagerData and unit.BuilderManagerData.EngineerManager
            local held_says = asks_for_work(held, unit)
            local own_says = asks_for_work(own, unit)
            if held_says and own_says then
                both = both + 1
            elseif own_says then
                only_own = only_own + 1
            elseif held_says then
                only_held = only_held + 1
            else
                neither = neither + 1
            end
            local held_name, own_name = tostring(held.LocationType), own and tostring(own.LocationType) or 'nil'
            if held_says ~= own_says and table.getn(examples) < 2 then
                table.insert(examples, string.format('cap=%s(%s) own=%s(%s)',
                    held_name, tostring(held_says), own_name, tostring(own_says)))
            end
            if held ~= own and table.getn(examples) < 3 then
                table.insert(examples, 'DIFFERENT-MGR:' .. held_name .. '/' .. own_name)
            end
        end
    end
    return string.format('pairs=%d bothYES=%d bothNO=%d capturedSaysNO(ownYES)=%d'
        .. ' capturedSaysYES(ownNO)=%d %s',
        pairs_asked, both, neither, only_own, only_held, table.concat(examples, ' '))
end
