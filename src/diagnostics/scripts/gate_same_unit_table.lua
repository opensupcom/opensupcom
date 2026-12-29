-- Whether the selection, the rollover and the list of idle engineers give the same table for a unit, and
-- another unit has another.
return function(id, other)
    local unit = GetUnitById(id)
    return GetSelectedUnits()[1] == unit and GetRolloverInfo().userUnit == unit
        and table.find(GetIdleEngineers(), unit) ~= nil and unit ~= GetUnitById(other)
end
