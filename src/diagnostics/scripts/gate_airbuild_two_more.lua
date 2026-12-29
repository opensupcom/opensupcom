-- Orders two more aircraft without a rally point. FAF's factory is busy until the one before has left it;
-- the global counts how often its script comes to that.
rawset(_G, '__osc_ab_rolloff', 0)
local shipped = __osc_ab.RolloffBody
if shipped then
    __osc_ab.RolloffBody = function(self)
        __osc_ab_rolloff = __osc_ab_rolloff + 1
        return shipped(self)
    end
end
IssueClearFactoryCommands({__osc_ab})
IssueBuildFactory({__osc_ab}, 'uea0101', 2)
