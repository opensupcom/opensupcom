-- The object that `make` gives, and its method; or a third value that says what is wrong. Protected,
-- because reading an unknown name may raise.
return function(make, method)
    local receiver = make()
    if receiver == nil then
        return nil, nil, 'receiver expression produced nil'
    end
    local ok, found = pcall(function() return receiver[method] end)
    if not ok then
        return receiver, nil, found
    end
    return receiver, found
end
