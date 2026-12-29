-- A transport that has waited 300 ticks for those who are to board it goes without them, and
-- stops who is still on the way to it (exe 0x0062b82d to 0x0062b894). So they have done with
-- that order and can be told anew, as the scripts of the computer do.
gate.want = 13
gate.ticks = 9000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2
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
    local x, z = site(80)
    WaitTicks(20)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function aboard(unit) return unit:IsUnitState('Attached') end
    local function orders(unit) return table.getn(unit:GetCommandQueue()) end

    -- What FAF's WatchUnitLoading does, which looks every 14 ticks: so many ticks later. The last one
    -- is older than the transport, so that its turn comes first, and still has way on it.
    for how, case in { ['ten ticks later'] = { 10, 0.05 }, ['two ticks later'] = { 2, 0.05 }, ['at once'] = { 0, 0.25, true } } do
        local ship, slow
        if case[3] then slow = place('uel0201', 76, 40) end
        ship = place('uea0107', 8, 40)
        local near = place('uel0201', 4, 40)
        slow = slow or place('uel0201', 76, 40)
        slow:SetSpeedMult(case[2])
        WaitTicks(3)
        IssueTransportLoad({ near, slow }, ship)
        local first = within(600, function() return aboard(near) end)
        gate.row(first and not aboard(slow) and slow:IsUnitState('Moving'), how .. ': the near one is aboard after ' .. tostring(first)
            .. ' ticks, the slow one walks')
        local gone = within(500, function() return not ship:IsUnitState('TransportLoading') end)
        gate.row(gone and orders(ship) == 0 and not aboard(slow), how .. ': the transport does not wait for ever, but ' .. tostring(gone) .. ' ticks more')
        WaitTicks(case[1])
        if case[1] == 10 then
            gate.row(orders(slow) == 0 and not slow:IsMoving(), how .. ' the slow one has done with the order as well: ' .. orders(slow) .. ' left')
        end
        slow:SetSpeedMult(1)
        IssueStop({ slow })
        IssueStop({ ship })
        IssueTransportLoad({ slow }, ship)
        local up = within(600, function() return aboard(slow) end)
        gate.row(up and slow:GetParent() == ship, how .. ': told anew it is aboard after ' .. tostring(up) .. ' ticks')
        WaitTicks(3)
        gate.row(orders(ship) == 0 and orders(slow) == 0 and table.getn(ship:GetCargo()) == 2, how .. ': both are carried, and nobody has an order left: '
            .. table.getn(ship:GetCargo()) .. ' aboard, ' .. orders(ship) .. ' and ' .. orders(slow))
        near:Destroy() slow:Destroy() ship:Destroy()
        WaitTicks(3)
    end
    gate.done()
end)
