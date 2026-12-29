-- The orders of a unit as the sim's scripts see them, a line for each: number, place, target, blueprint.
-- By moho.unit_methods, because FAF's Unit.lua puts the target's own place into x, y and z afterwards.
return function(id)
    local out = ''
    for _, order in moho.unit_methods.GetCommandQueue(GetEntityById(id)) do
        out = out .. string.format('%d %.0f %.0f %s %s\n', order.commandType, order.x, order.z,
            order.targetId or '-', order.blueprintId or '-')
    end
    return out
end
