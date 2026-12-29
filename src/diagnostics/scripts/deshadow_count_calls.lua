-- Counts the calls of a function of a module in the global __ds_<its name>.
return function(module, name)
    local functions = import(module)
    local original = rawget(functions, name)
    assert(type(original) == 'function', name .. ' missing')
    local counter = '__ds_' .. name
    rawset(_G, counter, 0)
    rawset(functions, name, function(argument)
        rawset(_G, counter, rawget(_G, counter) + 1)
        return original(argument)
    end)
end
