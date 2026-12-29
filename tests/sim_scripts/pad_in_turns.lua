-- More aircraft than a pad has places. Those without one go on with their patrol and come when
-- there is room (exe 0x0062f030 asks for a place before it sends anybody).
gate.want = 4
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
    local pad = place('ueb5202', 0, 0)
    local planes, been = {}, {}
    for i = 1, 12 do
        planes[i] = place('uea0102', -44 + 6 * i, 25)
        patrol(planes[i])
    end
    WaitTicks(5)
    for _, u in planes do u:SetFuelRatio(0.15) end
    local most = 0
    local all = within(3500, function()
        most = math.max(most, count(planes, function(u) return u:IsUnitState('Refueling') end))
        for i, u in planes do if on(u) then been[i] = true end end
        return count(planes, function(u) return u:GetFuelRatio() > 0.8 and not on(u) end) == 12
    end)
    gate.row(all, 'twelve aircraft are full again after ' .. tostring(all) .. ' ticks')
    gate.row(most > 1 and most < 12, 'never more than ' .. most .. ' of them on the way to it or on it')
    gate.row(table.getsize(been) == 12, table.getsize(been) .. ' of 12 were on it')
    gate.row(count(planes, function(u) return table.getn(u:GetCommandQueue()) == 2 end) == 12 and patrols(planes[12], 900),
        'and all are on patrol')
    gate.done()
end)
