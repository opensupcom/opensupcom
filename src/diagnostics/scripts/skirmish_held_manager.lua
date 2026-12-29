-- A manager that an engineer's thread holds: is its base still there, has it any builders, and is
-- AssigningTask set?
return function(army, manager)
    local base = manager.LocationType
    local there = base ~= nil and ArmyBrains[army].BuilderManagers[base] ~= nil
    local any = manager.BuilderData and manager.BuilderData['Any']
    return string.format('%s loc=%s liveLoc=%s builders=%d assigning=%s', tostring(manager), tostring(base),
        tostring(there), any and table.getn(any.Builders or {}) or -1, tostring(manager.AssigningTask))
end
