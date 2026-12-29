-- A homing missile from a script. One that CreateProjectile makes has no target and is gone before its
-- script hears of it (exe 0x006a2698). A child has the target of its parent.
function __osc_send_missile(from, blueprint, target, ...)
    local parent = from:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', unpack(arg))
    parent:SetNewTarget(target)
    local missile = parent:CreateChildProjectile(blueprint)
    parent:Destroy()
    return missile
end
