-- TrackingRadius is where a weapon begins to follow a target, MaxRadius where it fires.
gate.want = 5
gate.ticks = 2000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    -- The land unit in this game that tracks farthest beyond its own range.
    local pick, margin, radius
    for id, bp in __blueprints do
        local w = bp.Weapon and bp.Weapon[1]
        if w and w.Turreted and w.RangeCategory == 'UWRC_DirectFire' and w.ProjectileId and (w.MaxRadius or 0) >= 15
            and w.MaxRadius <= 40 and w.FireTargetLayerCapsTable.Land and bp.Physics.MotionType == 'RULEUMT_Land'
            and string.len(id) == 7 and string.sub(id, 2, 3) == 'el' and table.getn(bp.Weapon) == 1 then
            local over = ((w.TrackingRadius or 1) - 1) * w.MaxRadius
            if not margin or over > margin or (over == margin and id < pick) then
                pick, margin, radius = id, over, w.MaxRadius
            end
        end
    end
    local x, z = site(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local tank = place(pick, 'ARMY_1', 6, 30)
    tank:SetImmobile(true)
    local weapon = tank:GetWeapon(1)
    local target = place('ueb1101', 'ARMY_2', 6 + radius + 4, 30)
    target:SetCanTakeDamage(false)
    local fired = 0
    local shipped = weapon.OnWeaponFired
    weapon.OnWeaponFired = function(self) fired = fired + 1 return shipped(self) end
    local function watch(max)
        weapon:ChangeMaxRadius(max)
        WaitTicks(5)
        fired = 0
        local aimed = 0
        for _ = 1, 60 do
            WaitTicks(2)
            if weapon:GetCurrentTarget() == target then aimed = aimed + 1 end
        end
        return aimed, fired
    end
    local p, q = tank:GetPosition(), target:GetPosition()
    local distance = VDist2(p[1], p[3], q[1], q[3])
    local factor = weapon:GetBlueprint().TrackingRadius or 1
    local aimed, shots = watch(distance / factor * 0.97)
    gate.row(aimed == 0 and shots == 0, pick .. ', target beyond ' .. factor .. ' times its range: aimed ' .. aimed .. ', fired ' .. shots)
    aimed, shots = watch(distance + 1)
    gate.row(aimed > 0 and shots > 0, 'in range: aimed ' .. aimed .. ', fired ' .. shots)
    -- Out of range again, but inside the tracking radius where it has one.
    local max = factor > 1 and distance / (1 + (factor - 1) / 2) or distance - 1
    aimed, shots = watch(max)
    gate.row(shots == 0, 'range ' .. max .. ' of a distance of ' .. distance .. ', target held from before: fired ' .. shots)
    gate.row((aimed > 0) == (factor > 1), 'and aimed ' .. aimed .. ' with a tracking factor of ' .. factor)
    weapon:ChangeMaxRadius(1)
    WaitTicks(5)
    aimed, shots = watch(max)
    gate.row((aimed > 0) == (factor > 1) and shots == 0, 'taken anew at that distance: aimed ' .. aimed .. ', fired ' .. shots)
    gate.done()
end)
