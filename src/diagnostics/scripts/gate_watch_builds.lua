-- Makes a builder slow, and notes what its script hears of what it builds.
return function(id)
    local builder = GetEntityById(id)
    builder:SetBuildRate(1)
    rawset(_G, '__marks_heard', '')
    for _, name in {'OnStartBuild', 'OnStopBuild', 'OnFailedToBuild'} do
        local event, shipped = name, builder[name]
        builder[name] = function(self, a, b, c)
            rawset(_G, '__marks_heard', __marks_heard .. event .. ' ')
            return shipped(self, a, b, c)
        end
    end
end
