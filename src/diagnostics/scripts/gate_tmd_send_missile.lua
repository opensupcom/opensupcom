-- Sends a missile from the enemy at the defender: from 10 ogrids above the enemy, straight at it, with a
-- target, as a real one has, or it would fly to (0, 0, 0), and with damage, or a hit would show nothing. It
-- lives for 250 s, but its script may cut that to 0.5 s. What the scripts are called with is noted in
-- __osc_tmd_obs, because much can happen between two ticks.
return function(blueprint, speed)
    local missile = __osc_send_missile(__osc_s, blueprint, __osc_d, 0, 10, 0, 1, 0, 0)
    missile:SetVelocity(speed, 0, 0)
    missile:SetMaxSpeed(speed)
    missile:SetAcceleration(0)
    missile:SetNewTarget(__osc_d)
    missile:SetLifetime(250)
    missile:PassDamageData({DamageAmount = 10, DamageRadius = 0, DamageType = 'Normal', DamageFriendly = false})

    local seen = {
        impact = '', target = 0, killer = 0, killerArmy = -1, redirects = 0, friendlyRedirect = false,
        shortened = false, damage = 0, events = '', done = false,
    }
    __osc_tmd_obs = seen
    local function note(what)
        seen.events = seen.events .. 't' .. GetGameTick() .. ':' .. what .. ' '
    end
    local function note_place(self)
        local at = self:GetPosition()
        seen.x, seen.y, seen.z = at[1], at[2], at[3]
    end

    local SetNewTarget = missile.SetNewTarget
    missile.SetNewTarget = function(self, target)
        seen.redirects = seen.redirects + 1
        if target and target.GetArmy and target:GetArmy() == __osc_d:GetArmy() then
            seen.friendlyRedirect = true
        end
        note('target=' .. (target and target.GetEntityId and target:GetEntityId() or 0))
        return SetNewTarget(self, target)
    end

    local in_lost_target = false
    local OnLostTarget = missile.OnLostTarget
    missile.OnLostTarget = function(self)
        note('lostTarget')
        in_lost_target = true
        local result = OnLostTarget(self)
        in_lost_target = false
        return result
    end

    local lifetime = 250
    local SetLifetime = missile.SetLifetime
    missile.SetLifetime = function(self, seconds)
        if seen.friendlyRedirect and in_lost_target and seconds < lifetime then seen.shortened = true end
        lifetime = seconds
        note('lifetime=' .. seconds)
        return SetLifetime(self, seconds)
    end

    local OnImpact = missile.OnImpact
    missile.OnImpact = function(self, kind, target)
        seen.impact = kind
        seen.target = target and target:GetEntityId() or 0
        seen.defenderImpact = target == __osc_d
        seen.impactArmy = target and target:GetArmy() or -1
        note_place(self)
        note('impact=' .. kind .. '/target=' .. seen.target)
        local result = OnImpact(self, kind, target)
        seen.done = true
        return result
    end

    local OnKilled = missile.OnKilled
    missile.OnKilled = function(self, instigator, kind, overkill)
        seen.killer = instigator and instigator:GetEntityId() or 0
        seen.killerArmy = instigator and instigator:GetArmy() or -1
        note_place(self)
        note('killedBy=' .. seen.killer)
        local result = OnKilled(self, instigator, kind, overkill)
        seen.done = true
        return result
    end
end
