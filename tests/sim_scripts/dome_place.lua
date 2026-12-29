-- The middle of a shield is where its script hangs it: ShieldVerticalOffset, which is below
-- zero, from the middle of its unit's body, turned with the unit (exe 0x00680ab0). Vanilla's
-- shield around a single unit is a box one and a half times the body.
gate.ticks = 3000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
                    if not good then break end
                end
                if not good then break end
            end
            if good and not (GetUnitsInRect(Rect(x, z, x + size, z + size)) or {})[1] then return x, z end
        end
    end
    error('no site')
end

local kinds = { 'ueb4202', 'uab4301', 'urb4205', 'xsb4301', 'ual0307', 'uel0401', 'xea0306', 'uel0303' }
gate.want = 2 * table.getn(kinds) + 8

ForkThread(function()
    WaitTicks(1)
    SetAlliance(1, 2, 'Enemy') SetAlliance(2, 1, 'Enemy')
    for _, brain in { ArmyBrains[1], ArmyBrains[2] } do
        brain:GiveStorage('Energy', 1000000)
        brain:GiveResource('Energy', 1000000)
    end
    local x, z = site(64)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 74, z + 74)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    gate.watch(x + 32, z + 32, 60)
    local function place(bp, army, dx, dz, yaw)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, yaw or 0, 0)
    end
    -- Where its middle has to be, and how far it reaches.
    local function due(unit)
        local bp, p = unit:GetBlueprint(), unit:GetPosition()
        local s = bp.Defense.Shield
        return { p[1], p[2] + bp.SizeY / 2 + (s.ShieldVerticalOffset or 0), p[3] }, (s.ShieldSize or 0) / 2
    end
    local function raise(id)
        local unit = place(id, 'ARMY_2', 32, 32, math.pi / 5)
        unit:SetFireState(1) -- it holds its fire
        for _ = 1, 200 do
            if unit.MyShield and unit.MyShield:IsOn() then break end
            WaitTicks(1)
        end
        WaitTicks(5)
        return unit, unit.MyShield
    end
    for _, id in kinds do
        local unit, shield = raise(id)
        local at = due(unit)
        local gap = shield and VDist3(shield:GetPosition(), at) or 99
        gate.row(shield and shield:IsOn() and gap < 0.02, id .. "'s is " .. gap .. ' from where it hangs, ' .. at[2] - unit:GetPosition()[2] .. ' up')
        -- And it goes with the unit.
        if unit:GetBlueprint().Physics.MaxSpeed then
            IssueMove({ unit }, { x + 50, GetSurfaceHeight(x + 50, z + 44), z + 44 })
        end
        local worst = 0
        for _ = 1, 30 do
            WaitTicks(1)
            at = due(unit)
            local p = shield:GetPosition()
            worst = math.max(worst, VDist2(p[1], p[3], at[1], at[3]))
        end
        gate.row(worst < 0.5, id .. "'s stays with it: " .. worst)
        unit:Destroy()
        WaitTicks(2)
    end

    -- A blast just above the dome that is seen reaches it, and one a little higher does not.
    local tank = place('uel0201', 'ARMY_1', 2, 2)
    tank:SetFireState(1)
    local ship, shield = raise('uel0401')
    shield:SetShieldRegenRate(0)
    local at, reach = due(ship)
    local function lost(act)
        local before, body = shield:GetHealth(), ship:GetHealth()
        act()
        return before - shield:GetHealth(), body - ship:GetHealth()
    end
    local function blast(up)
        return lost(function() DamageArea(tank, { at[1], at[2] + reach + up, at[3] }, 0.5, 10, 'Normal', false) end)
    end
    local over = blast(0.3)
    gate.row(over > 0, 'a blast 0.3 above its top costs it ' .. over)
    over = blast(0.8)
    gate.row(over == 0, 'one 0.8 above it, that reaches 0.5: ' .. over)

    -- On the ground it covers a circle that is narrower than the sphere: what stands
    -- between the two is outside, and its shots stop at the dome.
    local foot = ship:GetPosition()[2]
    local ground = math.sqrt(reach * reach - (at[2] - foot) * (at[2] - foot))
    gate.row(ground < reach - 1, 'it covers ' .. ground .. ' on the ground, the sphere is ' .. reach)
    local hit, body = 0, 0
    local gun = CreateUnitHPR('uel0201', 'ARMY_1', at[1], GetSurfaceHeight(at[1], at[3] - reach + 0.3), at[3] - reach + 0.3, 0, 0, 0)
    gun:SetCanTakeDamage(false)
    IssueAttack({ gun }, ship)
    for _ = 1, 100 do
        local a, b = lost(function() WaitTicks(1) end)
        hit, body = hit + math.max(a, 0), body + math.max(b, 0)
    end
    gate.row(VDist2(gun:GetPosition()[1], gun:GetPosition()[3], at[1], at[3]) > ground, 'a tank stands outside of it')
    gate.row(hit > 0 and body == 0, 'and its shots cost the shield ' .. hit .. ' and the ship ' .. body)
    gun:Destroy()

    -- A shot from above stops at the top that is seen.
    local seen
    local shot = tank:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', 0, 0, 0, 0, -1, 0)
    Warp(shot, { at[1], at[2] + reach + 6, at[3] })
    shot:SetVelocity(0, -10, 0)
    shot:SetLifetime(10)
    local shipped = shot.OnImpact
    shot.OnImpact = function(self, kind, other)
        seen = { kind, self:GetPosition()[2] }
        return shipped(self, kind, other)
    end
    for _ = 1, 60 do
        if seen then break end
        WaitTicks(1)
    end
    gate.row(seen and seen[1] == 'Shield', 'a shot from above meets ' .. tostring(seen and seen[1]))
    gate.row(seen and math.abs(seen[2] - at[2] - reach) < 0.3, 'at its top: ' .. tostring(seen and seen[2] - at[2] - reach) .. ' off')

    -- What is inside is under it: a blast there costs the ship and not the shield.
    local a, b = lost(function() DamageArea(tank, { at[1], foot + 1, at[3] }, 0.5, 10, 'Normal', false) end)
    gate.row(a == 0 and b > 0, 'a blast inside costs the shield ' .. a .. ' and the ship ' .. b)
    ship:Destroy()
    tank:Destroy()
    gate.done()
end)
