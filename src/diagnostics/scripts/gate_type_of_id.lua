-- What GetEntityId answers for a unit, and its type. The two states find a unit by functions of their own.
return function(finder, id)
    local answer = rawget(_G, finder)(id):GetEntityId()
    return type(answer) .. ' ' .. answer
end
