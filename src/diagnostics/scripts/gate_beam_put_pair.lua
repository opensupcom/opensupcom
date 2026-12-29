-- Puts a unit with a beam and a building for it to shoot at, and gives the order.
return function(shooter, target, x, z, target_x)
    __osc_b = CreateUnit(shooter, 1, x, GetSurfaceHeight(x, z), z)
    __osc_bt = CreateUnit(target, 2, target_x, GetSurfaceHeight(target_x, z), z)
    __osc_b:SetHealth(__osc_b, __osc_b:GetMaxHealth())
    __osc_bt:SetHealth(__osc_bt, __osc_bt:GetMaxHealth())
    __osc_bhp0 = __osc_bt:GetHealth()
    IssueAttack({__osc_b}, __osc_bt)
end
