-- Sends an aircraft 240 ogrids along both axes. A wrapper round OnMotionHorzEventChange counts its events by
-- name in __am_ev, and looks whether the script has then made the effects of TopSpeed (`bag`).
-- `qualifies`: the blueprint has such effects.
return function(blueprint, x, z)
    local unit = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    if not unit then return end
    unit:SetHealth(unit, unit:GetMaxHealth())
    table.insert(__am, unit)

    local effects = unit:GetBlueprint().Display
    effects = effects and effects.MovementEffects
    effects = effects and effects.Air
    __am_ev[unit:GetEntityId()] = {
        Cruise = 0, TopSpeed = 0, Stopping = 0, Stopped = 0, Moving = 0, bag = -1,
        qualifies = effects and (effects.Contrails ~= nil and unit.ContrailEffects ~= nil
            or effects.TopSpeedFX ~= nil) or false,
    }

    local old = unit.OnMotionHorzEventChange
    unit.OnMotionHorzEventChange = function(self, new, before)
        local result = old(self, new, before)
        local seen = rawget(__am_ev, self:GetEntityId())
        if seen and seen[new] ~= nil then
            seen[new] = seen[new] + 1
            if new == 'TopSpeed' and seen.bag < 0 then
                seen.bag = table.getn(self.TopSpeedEffectsBag or {})
            end
        end
        return result
    end
    IssueMove({unit}, {x + 240, GetSurfaceHeight(x + 240, z + 240), z + 240})
end
