-- Notes what the building's script does with a hit: did it begin, did it end, was there an error, and was
-- AdjustHealth called?
__osc_sd = {enter = 0, ret = 0, adj = 0, err = 'none', amt = 0, dtype = 'none', delta = 0}
local OnDamage, AdjustHealth = __osc_str.OnDamage, __osc_str.AdjustHealth
__osc_str.OnDamage = function(self, instigator, amount, vector, kind)
    __osc_sd.enter = __osc_sd.enter + 1
    __osc_sd.amt = amount
    __osc_sd.dtype = tostring(kind)
    local ran, why = pcall(OnDamage, self, instigator, amount, vector, kind)
    if ran then
        __osc_sd.ret = __osc_sd.ret + 1
    else
        __osc_sd.err = tostring(why)
    end
end
__osc_str.AdjustHealth = function(self, instigator, delta)
    __osc_sd.adj = __osc_sd.adj + 1
    __osc_sd.delta = delta
    return AdjustHealth(self, instigator, delta)
end
