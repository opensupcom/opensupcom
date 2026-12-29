-- Notes the place that a unit's script is told to look at, as "x z".
return function(id)
    rawset(_G, '__live_seen', '')
    GetEntityById(id).OnTargetLocation = function(self, at)
        rawset(_G, '__live_seen', at[1] .. ' ' .. at[3])
    end
end
