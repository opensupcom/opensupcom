-- Compares FAF's own names of the orders with a list "number=name;number=name". Returns what differs.
return function(list)
    local names = import('/lua/sim/commands/shared.lua').UnitQueueDataToCommand
    local out = ''
    for number, name in string.gfind(list, '(%d+)=([^;]+)') do
        local entry = names[tonumber(number)]
        if entry.Type ~= name then out = out .. number .. ' is ' .. tostring(entry.Type) .. ' ' end
    end
    return out
end
