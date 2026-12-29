-- Makes a silo build a missile in ten blocks, with an army that can pay for one a tick, and counts how often
-- its script hears that one is begun and done.
return function(id)
    local silo = GetEntityById(id)
    for i = 1, silo:GetWeaponCount() do
        local weapon = silo:GetWeapon(i)
        if weapon:GetBlueprint().CountedProjectile then
            silo:SetBuildRate(weapon:GetProjectileBlueprint().Economy.BuildTime)
        end
    end
    silo:SetProductionPerSecondMass(1000000)
    silo:SetProductionPerSecondEnergy(100000000)
    silo:SetProductionActive(true)
    rawset(_G, '__live_silo', {start = 0, done = 0})
    local OnSiloBuildStart, OnSiloBuildEnd = silo.OnSiloBuildStart, silo.OnSiloBuildEnd
    silo.OnSiloBuildStart = function(self, weapon)
        __live_silo.start = __live_silo.start + 1
        if OnSiloBuildStart then OnSiloBuildStart(self, weapon) end
    end
    silo.OnSiloBuildEnd = function(self, weapon)
        __live_silo.done = __live_silo.done + 1
        if OnSiloBuildEnd then OnSiloBuildEnd(self, weapon) end
    end
end
