-- Whether a unit that works on another and guards it answers with that one's table, and the other with nil.
return function(id, other)
    local unit, target = GetUnitById(id), GetUnitById(other)
    return unit:GetFocus() == target and unit:GetGuardedEntity() == target and target:GetFocus() == nil
        and target:GetGuardedEntity() == nil and target:GetCreator() == nil
end
