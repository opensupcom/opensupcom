-- Loads a module of the game and returns one class of it.
return function(module, class)
    local ok, loaded = pcall(import, module)
    if ok and type(loaded) == 'table' then
        return loaded[class]
    end
    WARN(module .. ' import error: ' .. tostring(loaded))
end
