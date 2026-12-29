-- The pad goes while an aircraft is on its way to it. It flies to another one if there is one,
-- and else goes on with its patrol. And one on a pad is told to stop.
gate.want = 5
gate.ticks = 5000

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
    local pad, other = place('ueb5202', 0, 0)
    local u = place('uea0102', -20, 25)
    patrol(u)
    WaitTicks(30)
    u:SetFuelRatio(0.15)
    local going = within(100, function() return u:IsUnitState('Refueling') end)
    WaitTicks(20)
    gate.row(going and not on(u), 'it is on its way to the pad')
    pad:Destroy()
    WaitTicks(2)
    gate.row(not u:IsUnitState('Refueling') and patrols(u, 900), 'the pad is destroyed, and it goes on with its patrol')
    pad, other = place('ueb5202', 0, 0), place('ueb5202', 20, 0)
    u:SetFuelRatio(0.15)
    going = within(100, function() return u:IsUnitState('Refueling') end)
    WaitTicks(20)
    gate.row(going and not on(u), 'there are two, and it is on its way')
    pad:Destroy()
    local there = within(1500, function() return on(u) end)
    gate.row(there and VDist3(u:GetPosition(), other:GetPosition()) < 8, 'the first is destroyed, and it is on the second after ' .. tostring(there) .. ' ticks')
    -- Told to stop while it is on it, it goes up and lands where there is room.
    IssueClearCommands({ u })
    local down = within(600, function()
        local p = u:GetPosition()
        return not on(u) and u:GetCurrentLayer() == 'Land' and p[2] - GetSurfaceHeight(p[1], p[3]) < 1
    end)
    gate.row(down, 'told to stop on the pad it is on the ground after ' .. tostring(down) .. ' ticks')
    gate.done()
end)
