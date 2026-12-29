-- The orders of a unit as the interface's scripts see them, a line for each: name and place.
return function(id)
    local out = ''
    for _, order in GetUnitById(id):GetCommandQueue() do
        out = out .. string.format('%s %.0f %.0f\n', order.type, order.position[1], order.position[3])
    end
    return out
end
