-- A Lobo, whose shell shows the place that it hits, and an enemy building for it to shoot at.
return function(x, z)
    __osc_el = CreateUnit('uel0103', 1, x, GetSurfaceHeight(x, z), z)
    if not __osc_el then return end
    __osc_et = CreateUnit('ueb1101', 2, x + 26, GetSurfaceHeight(x + 26, z), z)
    if not __osc_et then return 'no target' end
    __osc_et:SetMaxHealth(400000)
    __osc_et:SetHealth(__osc_et, 400000)
    IssueAttack({__osc_el}, __osc_et)
    return __osc_el:GetEntityId()
end
