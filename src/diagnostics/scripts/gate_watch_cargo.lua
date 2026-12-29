-- Counts the steps by which a transport that is shot takes its cargo along: the script marks the cargo
-- (FlagCargo), the transport falls and reaches the ground (OnImpact), and the cargo dies (KillCrashedCargo).
-- `flagged` is how many FlagCargo has taken. ShallSink and DestroyUnit are FAF's only.
local seen = {
    flag = 0, flagged = -1, impact = 0, kcc = 0, cgKilled = 0, cgKill = 0, cgKillInst = '-', dt = 0, du = 0,
    destroy = 0, intel = 0, fork = 0, forkRet = '?', sink = '?', err = 'none', cgErr = 'none',
    -- FlagCargo passes over commanders.
    isCmd = EntityCategoryContains(categories.COMMAND, __osc_cg),
}
__osc_cx = seen

-- Counts the calls of a method in seen[key].
local function count(unit, method, key)
    local shipped = unit[method]
    unit[method] = function(self, ...)
        seen[key] = seen[key] + 1
        return shipped(self, unpack(arg))
    end
end
count(__osc_tr, 'OnImpact', 'impact')
count(__osc_tr, 'KillCrashedCargo', 'kcc')
count(__osc_cg, 'DisableUnitIntel', 'intel')
count(__osc_cg, 'DestroyUnit', 'du')
count(__osc_cg, 'Destroy', 'destroy')

local FlagCargo = __osc_tr.FlagCargo
__osc_tr.FlagCargo = function(self, suicide)
    seen.flag = seen.flag + 1
    local ran, why = pcall(FlagCargo, self, suicide)
    if not ran then seen.err = tostring(why) end
    seen.flagged = 0
    for _ in self.cargo or {} do seen.flagged = seen.flagged + 1 end
end
local OnKilled = __osc_cg.OnKilled
__osc_cg.OnKilled = function(self, instigator, kind, overkill)
    seen.cgKilled = seen.cgKilled + 1
    local ran, why = pcall(OnKilled, self, instigator, kind, overkill)
    if not ran then seen.cgErr = tostring(why) end
end
local Kill = __osc_cg.Kill
__osc_cg.Kill = function(self, instigator, kind, overkill)
    seen.cgKill = seen.cgKill + 1
    seen.cgKillInst = type(instigator)
    return Kill(self, instigator, kind, overkill)
end
local ForkThread = __osc_cg.ForkThread
__osc_cg.ForkThread = function(self, body, ...)
    seen.fork = seen.fork + 1
    local thread = ForkThread(self, body, unpack(arg))
    seen.forkRet = type(thread)
    return thread
end
local DeathThread = __osc_cg.DeathThread
__osc_cg.DeathThread = function(self, overkill, instigator)
    seen.dt = seen.dt + 1
    local ran, sinks = pcall(function() return self:ShallSink() end)
    seen.sink = (ran and '' or 'raised:') .. tostring(sinks)
    return DeathThread(self, overkill, instigator)
end
