-- Without a pad in reach an aircraft stays on patrol until the tank is empty, and after that: a
-- third or a quarter as fast (AirUnit.OnRunOutOfFuel), and nothing else happens to it.
gate.want = 5
gate.ticks = 4000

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
    local u = place('uea0102', -20, 25)
    local dry, got = 0, 0
    for name, tell in { OnRunOutOfFuel = function() dry = dry + 1 end, OnGotFuel = function() got = got + 1 end } do
        local shipped, says = u[name], tell
        u[name] = function(self) says() shipped(self) end
    end
    patrol(u)
    WaitTicks(60)
    local function speed(ticks)
        local top = 0
        within(ticks, function()
            local a, b, c = u:GetVelocity()
            top = math.max(top, math.sqrt(a * a + c * c))
        end)
        return top
    end
    local fast = speed(150)
    u:SetFuelRatio(0.001)
    local empty = within(60, function() return u:GetFuelRatio() == 0 end)
    gate.row(empty and dry == 1, 'the tank is empty, and its script hears of it once: ' .. dry)
    WaitTicks(60)
    local slow = speed(300)
    gate.row(slow > 0.15 * fast and slow < 0.5 * fast, string.format('it flies at %.2f of its speed', slow / fast))
    gate.row(not u:IsDead() and patrols(u, 1500), 'and goes on with its patrol')
    local pad = place('ueb5202', 0, 0)
    local reach = pad:GetBlueprint().AI.StagingPlatformScanRadius
    gate.row(reach > 45, 'a pad looks ' .. reach .. ' around itself')
    local there = within(2000, function() return on(u) end)
    local full = within(500, function() return not on(u) end)
    gate.row(there and full and got == 1, 'one is built, and it goes there: on it after ' .. tostring(there) .. ' ticks, full after ' .. tostring(full))
    gate.done()
end)
