-- Notes the steps by which an aircraft that is shot over water sinks: OnImpact, DeathThread, StartSinking
-- and the Sinker, the projectile that takes it down.
__osc_stage = {}
local plane = __osc_wplane

local OnImpact = plane.OnImpact
plane.OnImpact = function(self, with)
    __osc_stage.impact = tostring(with)
    __osc_stage.collider = tostring(self.colliderProj ~= nil)
    __osc_stage.deathWep = tostring(self.deathWep ~= nil)
    return OnImpact(self, with)
end
local ShallSink = plane.ShallSink
plane.ShallSink = function(self)
    local sinks = ShallSink(self)
    __osc_stage.shallSink = tostring(sinks)
    return sinks
end
local StartSinking = plane.StartSinking
plane.StartSinking = function(self, callback)
    __osc_stage.startSinking = 'yes'
    return StartSinking(self, callback)
end
local CreateProjectileAtBone = plane.CreateProjectileAtBone
plane.CreateProjectileAtBone = function(self, path, bone)
    local shot = CreateProjectileAtBone(self, path, bone)
    if path and string.find(path, 'Sinker') then
        __osc_sinker = shot
        __osc_stage.sinkerMade = tostring(shot ~= nil)
        local ran, height = pcall(function() return shot:GetPosition()[2] end)
        __osc_stage.sinkerY0 = ran and tostring(height) or 'err'
        -- It reads Physics.SinkSpeed, so it needs its blueprint.
        local found, bp = pcall(function() return shot:GetBlueprint() end)
        __osc_stage.sinkerBp = found and tostring(bp) or 'err'
        if found and bp then
            __osc_stage.sinkerSink = tostring(bp.Physics and bp.Physics.SinkSpeed)
            __osc_stage.sinkerLife = tostring(bp.Physics and bp.Physics.Lifetime)
        end
    end
    return shot
end
local DestroyUnit = plane.DestroyUnit
plane.DestroyUnit = function(self, overkill)
    __osc_stage.destroyUnit = 'yes'
    return DestroyUnit(self, overkill)
end
