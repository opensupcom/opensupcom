-- Whether what `make` gives has all functions of the list "a,b,c". Lazy variables are tables with
-- __call, so anything that can be called counts.
local function can_be_called(value)
    if type(value) == 'function' then
        return true
    end
    local meta = getmetatable(value)
    return meta ~= nil and meta.__call ~= nil
end

return function(make, members)
    local value = make()
    if value == nil then
        return 'returned nil'
    end
    local missing = {}
    for name in string.gfind(members, '[^,]+') do
        local member = nil
        local ok = pcall(function() member = value[name] end)
        if not ok or not can_be_called(member) then
            table.insert(missing, name .. '=' .. (ok and type(member) or 'error'))
        end
    end
    if table.getn(missing) == 0 then
        return 'ok'
    end
    return 'not callable: ' .. table.concat(missing, ' ')
end
