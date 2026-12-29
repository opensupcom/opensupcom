-- Makes a unit with turrets. Returns its id, the labels of the turrets of which it lacks a bone ("a;b;"),
-- and the FiringTolerance of each that states one ("a=2;b=1;").
return function(blueprint, x, z)
    __osc_au = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    if not __osc_au then return end
    local bad, tolerances = '', ''
    for _, w in __osc_au:GetBlueprint().Weapon do
        if w.Turreted == true then
            local whole = true
            for _, bone in {w.TurretBoneYaw, w.TurretBonePitch, w.TurretBoneMuzzle} do
                -- ValidateBone raises an error for a bone that is missing.
                local ran, there = pcall(__osc_au.ValidateBone, __osc_au, bone)
                if not ran or not there then whole = false end
            end
            if not whole then bad = bad .. (w.Label or '?') .. ';' end
            if w.FiringTolerance then
                tolerances = tolerances .. (w.Label or '?') .. '=' .. w.FiringTolerance .. ';'
            end
        end
    end
    return __osc_au:GetEntityId(), bad, tolerances
end
