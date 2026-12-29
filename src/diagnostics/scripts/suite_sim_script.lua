-- The global `gate`, by which a file of tests/sim_scripts says what it has found. C++ adds what
-- no function of the game can answer (test_sim_script).
gate = { rows = {}, n = 0, want = 0, finished = 0, ticks = 3000 }

gate.row = function(ok, text)
    gate.n = gate.n + 1
    gate.rows[gate.n] = { ok and 1 or 0, tostring(text) }
end

gate.done = function()
    gate.finished = 1
end

gate.watch = function(x, z, radius)
    local spec = { X = x, Z = z, Radius = radius, LifeTime = -1, Army = 1,
        Omni = false, Radar = false, Vision = true, WaterVision = true }
    local marker = import('/lua/sim/VizMarker.lua').VizMarker(spec)
    WaitTicks(table.getn(ListArmies()) + 1)
    return marker
end

-- What homes and has no target is gone before its script hears of it (exe 0x006a2698), so nothing
-- that CreateProjectile makes can home. A child has the target of its parent.
gate.send = function(from, blueprint, target, x, y, z, dx, dy, dz)
    local parent = from:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', x, y, z, dx, dy, dz)
    if target.GetPosition then
        parent:SetNewTarget(target)
    else
        parent:SetNewTargetGround(target)
    end
    local shot = parent:CreateChildProjectile(blueprint)
    parent:Destroy()
    return shot
end
