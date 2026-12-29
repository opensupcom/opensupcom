-- Makes a factory quick, and counts how often its script hears that the queue repeats or no longer does.
return function(id)
    local factory = GetEntityById(id)
    factory:SetBuildRate(400)
    rawset(_G, '__live_repeat', {on = 0, off = 0})
    factory.OnStartRepeatQueue = function()
        __live_repeat.on = __live_repeat.on + 1
    end
    factory.OnStopRepeatQueue = function()
        __live_repeat.off = __live_repeat.off + 1
    end
end
