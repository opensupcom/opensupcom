-- Makes a missile defence that notes the damage it takes, and an enemy 40 ogrids away for the missiles to
-- come from. Also counts how often the scripts' flare has seen a projectile.
return function(blueprint, x, z)
    __osc_d = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    __osc_d:SetHealth(__osc_d, __osc_d:GetMaxHealth())
    local OnDamage = __osc_d.OnDamage
    __osc_d.OnDamage = function(self, instigator, amount, vector, kind)
        local before = self:GetHealth()
        local result = OnDamage(self, instigator, amount, vector, kind)
        local seen = rawget(_G, '__osc_tmd_obs')
        if seen and not seen.done then
            seen.damage = seen.damage + math.max(0, before - self:GetHealth())
        end
        return result
    end
    __osc_s = CreateUnit(blueprint, 2, x - 40, GetSurfaceHeight(x - 40, z) + 4, z)

    rawset(_G, '__osc_flare_fired', 0)
    if not rawget(_G, '__osc_flare_wrapped') then
        rawset(_G, '__osc_flare_wrapped', true)
        local Flare = import('/lua/defaultantiprojectile.lua').Flare
        local OnCollisionCheck = Flare.OnCollisionCheck
        Flare.OnCollisionCheck = function(self, other)
            rawset(_G, '__osc_flare_fired', rawget(_G, '__osc_flare_fired') + 1)
            return OnCollisionCheck(self, other)
        end
    end
end
