-- Starts the shipped threads that leave the marks of a tank's treads. The unit's movement starts them, on
-- ground that shows marks.
return function(id)
    local unit = GetEntityById(id)
    local threads = {}
    unit.TreadSuspend = nil
    for _, mark in unit:GetBlueprint().Display.MovementEffects.Land.Treads.TreadMarks do
        table.insert(threads, ForkThread(unit.CreateTreadsThread, unit, mark, 'T'))
    end
    rawset(_G, '__orders_treads', threads)
end
