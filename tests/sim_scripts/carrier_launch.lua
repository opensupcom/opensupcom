-- A carrier that is to unload stays where it is and launches its aircraft, one every second
-- tick, and they keep watch at the place it was given (CUnitCarrierLaunch, exe 0x0060dad0). A
-- submerged one comes up first. A pad lets them go as well, and they go to the place
-- (0x0062cf99, 0x0062d402).
gate.want = 13
gate.ticks = 9000

local function site(size, wet)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    if wet then good = GetSurfaceHeight(x + dx, z + dz) - ground > 8
                    else good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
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
    local wx, wz = site(40, true)
    local lx, lz = site(40)
    local function place(id, x, z)
        return CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function far(unit, x, z)
        local at = unit:GetPosition()
        return VDist2(at[1], at[3], x, z)
    end
    local function orders(unit) return table.getn(unit:GetCommandQueue()) end
    local function stock(ship, n)
        local planes = {}
        local at = ship:GetPosition()
        for i = 1, n do planes[i] = place('uaa0102', at[1] + 3 * i, at[3] + 6) end
        WaitTicks(3)
        for _, plane in planes do ship:AddUnitToStorage(plane) end
        WaitTicks(5)
        return planes
    end
    -- The ticks on which they leave, first to last.
    local function leave(planes, ticks)
        local gone, n = {}, 0
        for tick = 1, ticks do
            WaitTicks(1)
            for i, plane in planes do
                if not gone[i] and not plane:IsUnitState('Attached') then
                    gone[i], n = tick, n + 1
                end
            end
            if n == table.getn(planes) then break end
        end
        table.sort(gone)
        return n, gone[1], gone[n]
    end

    local ship = place('uas0303', wx + 20, wz + 20)
    local planes = stock(ship, 3)
    for _, to in { { wx + 20, wz + 10, 'ten ogrids astern' }, { lx + 20, lz + 20, 'inland' } } do
        local at = { unpack(ship:GetPosition()) }
        IssueTransportUnload({ ship }, { to[1], GetSurfaceHeight(to[1], to[2]), to[2] })
        local n, first, last = leave(planes, 300)
        gate.row(n == 3 and last - first == 4, 'told to unload ' .. to[3] .. ' it launches ' .. n .. ' of 3, from tick '
            .. tostring(first) .. ' to ' .. tostring(last))
        WaitTicks(5)
        gate.row(orders(ship) == 0 and far(ship, at[1], at[3]) < 0.5, 'its order is over, and it has moved by ' .. far(ship, at[1], at[3]))
        WaitTicks(900)
        local there, watching = 0, 0
        for _, plane in planes do
            if far(plane, to[1], to[2]) < 40 then there = there + 1 end
            if orders(plane) == 1 and plane.CanTakeDamage and plane:GetCurrentLayer() == 'Air' then watching = watching + 1 end
        end
        gate.row(there == 3 and watching == 3, there .. ' of them are there and ' .. watching .. ' keep watch')
        for _, plane in planes do plane:Destroy() end
        planes = stock(ship, 3)
    end
    for _, plane in planes do plane:Destroy() end
    ship:Destroy()
    WaitTicks(5)

    ship = place('ues0401', wx + 20, wz + 20)
    WaitTicks(5)
    IssueDive({ ship })
    local down = within(400, function() return ship:GetCurrentLayer() == 'Sub' end)
    planes = stock(ship, 2)
    IssueTransportUnload({ ship }, { wx + 20, GetSurfaceHeight(wx + 20, wz + 60), wz + 60 })
    local n, first = leave(planes, 900)
    gate.row(down and n == 2, 'a submerged carrier launches ' .. n .. ' of 2')
    gate.row(first and first > 10 and ship:GetCurrentLayer() == 'Water', 'when it has come up: the first after ' .. tostring(first) .. ' ticks')

    local pad, plane = place('ueb5202', lx + 10, lz + 10), place('uaa0102', lx + 10, lz + 16)
    WaitTicks(5)
    IssueTransportLoad({ plane }, pad)
    local on = within(400, function() return plane:IsUnitState('Attached') end)
    IssueTransportUnload({ pad }, { lx + 35, GetSurfaceHeight(lx + 35, lz + 35), lz + 35 })
    local off = within(100, function() return not plane:IsUnitState('Attached') end)
    gate.row(on and off, 'a pad lets an aircraft go after ' .. tostring(off) .. ' ticks')
    WaitTicks(5)
    local came = within(300, function() return far(plane, lx + 35, lz + 35) < 6 end)
    gate.row(orders(pad) == 0 and came, 'its order is over, and the aircraft gets to the place: ' .. tostring(came))
    WaitTicks(100)
    gate.row(not plane:IsDead() and orders(plane) == 0, 'and has nothing more to do there')

    -- Of two that came to be refuelled one is picked out: it goes there and the other
    -- stays. As a click gives it, the one that is picked has the order too and no other.
    pad:Destroy()
    plane:Destroy()
    WaitTicks(5)
    local two = { place('uaa0102', lx + 2, lz + 25), place('uaa0103', lx + 18, lz + 25) }
    pad = place('ueb5202', lx + 10, lz + 10)
    ForkThread(function() -- they are not done before the test is
        while true do
            for _, one in two do if not one:IsDead() then one:SetFuelRatio(0.1) end end
            WaitTicks(1)
        end
    end)
    for _, one in two do
        IssuePatrol({ one }, { lx + 2, GetSurfaceHeight(lx + 2, lz + 30), lz + 30 })
        IssuePatrol({ one }, { lx + 30, GetSurfaceHeight(lx + 30, lz + 30), lz + 30 })
    end
    on = within(1500, function() return two[1]:IsUnitState('Attached') and two[2]:IsUnitState('Attached') end)
    IssueClearCommands({ two[1] })
    IssueTransportUnloadSpecific({ pad }, categories.uaa0102, { lx + 35, GetSurfaceHeight(lx + 35, lz + 35), lz + 35 })
    WaitTicks(10)
    gate.row(on and not two[1]:IsUnitState('Attached') and two[2]:IsUnitState('Attached') and orders(pad) == 0,
        'the one that is picked leaves the pad, the other does not')
    came = within(300, function() return far(two[1], lx + 35, lz + 35) < 6 end)
    gate.row(came and two[2]:IsUnitState('Attached'), 'it gets to the place: ' .. tostring(came))
    gate.done()
end)
