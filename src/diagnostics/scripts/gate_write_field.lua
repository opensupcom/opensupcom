-- Writes a field into a value of that kind and takes it away again. Returns what another value of the kind
-- reads there meanwhile, and the error.
return function(kind)
    local kinds = {number = {5, 0}, string = {'a', 'b'}, boolean = {false, true}}
    kinds['function'] = {function() end, function() end}
    local target, other = unpack(kinds[kind] or {})
    local ran, why = pcall(function() target.zz = 7 end)
    local read = other.zz
    if ran then target.zz = nil end
    return tostring(read) .. ' ' .. tostring(why)
end
