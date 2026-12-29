-- Makes an aircraft 40 ogrids above the ground. One that is shot has to fall, because vanilla blows up every
-- second one in the air by chance.
return function(blueprint, x, z)
    rawset(_G, '__osc_ac', CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z))
    if not __osc_ac then return end
    __osc_ac:SetHealth(__osc_ac, __osc_ac:GetMaxHealth())
    __osc_ac.DestroyNoFallRandomChance = 1
    local at = __osc_ac:GetPosition()
    Warp(__osc_ac, {at[1], at[2] + 40, at[3]})
end
