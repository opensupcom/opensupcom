-- The last order of a unit, as the interface sees it: "Move 12 34".
return function(id)
    local queue = GetUnitById(id):GetCommandQueue()
    local order = queue[table.getn(queue)]
    return order and string.format('%s %.0f %.0f', order.type, order.position[1], order.position[3]) or ''
end
