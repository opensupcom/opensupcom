-- An aircraft on patrol with less than a fifth of its fuel flies to a pad that is near enough,
-- at its own height, comes down onto it, leaves it full and goes on with its patrol (exe
-- 0x0061c19a, 0x00621a10). One without fuel gets there too, only slower.
gate.want = 15
gate.ticks = 6000

-- Level dry ground.
local function site(size)
    for z = 80, 900, 8 do
        for x = 80, 900, 8 do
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
    local x, z = site(48)
    x, z = x + 12, z + 12
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local p = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function away(u, dx, dz)
        local p = u:GetPosition()
        return VDist2(p[1], p[3], x + dx, z + dz)
    end
    local function on(u) return u:IsUnitState('Attached') end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function count(units, test)
        local n = 0
        for _, u in units do if test(u) then n = n + 1 end end
        return n
    end
    -- There and back, a pad's length to the side of it.
    local function patrol(u)
        IssuePatrol({ u }, spot(-40, 25))
        IssuePatrol({ u }, spot(40, 25))
    end
    local function patrols(u, ticks)
        return within(ticks, function() return away(u, -40, 25) < 15 end)
            and within(ticks, function() return away(u, 40, 25) < 15 end) and table.getn(u:GetCommandQueue()) == 2
    end
    local pad = place('ueb5202', 0, 0)
    -- With wings, a bomber with wings, and one that hovers.
    for _, id in { 'uea0102', 'uea0103', 'uea0203' } do
        local u = place(id, -20, 25)
        patrol(u)
        WaitTicks(30)
        u:SetFuelRatio(0.15)
        local far, high, ticks = u:GetBlueprint().Air.StartTurnDistance + 8, 0, 0
        local tick = within(1500, function()
            local p = u:GetPosition()
            if away(u, 0, 0) > far then high, ticks = high + p[2] - GetSurfaceHeight(p[1], p[3]), ticks + 1 end
            return on(u)
        end)
        gate.row(tick, id .. ' is on the pad after ' .. tostring(tick) .. ' ticks')
        gate.row(ticks > 5 and high / ticks > u:GetBlueprint().Physics.Elevation / 2,
            string.format('it comes at its own height, %.1f of %d', high / ticks, u:GetBlueprint().Physics.Elevation))
        local full = within(1500, function() return not on(u) end)
        gate.row(full and u:GetFuelRatio() > 0.98, 'and leaves it full after ' .. tostring(full) .. ' ticks')
        gate.row(patrols(u, 900), 'and goes on with its patrol')
        u:Destroy()
    end
    -- Dry before it is there, from close by and not facing it.
    local u = place('uea0101', -20, 20)
    local dry = 0
    local shipped = u.OnRunOutOfFuel
    u.OnRunOutOfFuel = function(self) dry = dry + 1 shipped(self) end
    WaitTicks(5)
    u:SetFuelRatio(0.004)
    patrol(u)
    local tick = within(1500, function() return on(u) end)
    gate.row(tick and dry == 1, 'one that runs dry on its way is on the pad after ' .. tostring(tick) .. ' ticks; dry ' .. dry)
    within(1500, function() return not on(u) end)
    gate.row(u:GetFuelRatio() > 0.98 and patrols(u, 900), 'and flies as before when it is full')
    -- A guard looks for a pad in the same way (Moho 0x101fedb1).
    local tank, guard = place('uel0201', 20, 20), place('uea0203', 0, 25)
    IssueGuard({ guard }, tank)
    WaitTicks(30)
    guard:SetFuelRatio(0.15)
    tick = within(1500, function() return on(guard) end)
    within(1500, function() return not on(guard) end)
    WaitTicks(100)
    gate.row(tick and guard:GetFuelRatio() > 0.9 and away(guard, 20, 20) < 25 and guard:GetGuardedUnit() == tank,
        'one that guards goes there too, after ' .. tostring(tick) .. ' ticks, and guards again')
    gate.done()
end)
