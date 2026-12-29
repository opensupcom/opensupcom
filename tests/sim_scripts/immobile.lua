-- A unit its script made immobile stays where it is and keeps its order. Heavy artillery stands
-- still while it is unpacked; sent somewhere, it lets go of its target, packs, and goes.
gate.want = 7
gate.ticks = 3000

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
    local x, z = site(60)
    WaitTicks(60)
    gate.watch(x + 30, z + 30, 60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function far(unit, p)
        local q = unit:GetPosition()
        return VDist2(p[1], p[3], q[1], q[3])
    end
    -- Ticks until test() holds, or nil.
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function orders(unit) return table.getn(unit:GetCommandQueue()) end

    local tank = place('uel0201', 'ARMY_1', 10, 10)
    WaitTicks(3)
    tank:SetImmobile(true)
    local from = spot(10, 10)
    IssueMove({ tank }, spot(10, 30))
    WaitTicks(60)
    gate.row(far(tank, from) < 0.01 and orders(tank) == 1,
        'an immobile tank stays and keeps its order: moved ' .. far(tank, from) .. ', orders ' .. orders(tank))
    tank:SetImmobile(false)
    local took = within(300, function() return orders(tank) == 0 end)
    gate.row(took and far(tank, spot(10, 30)) < 1.5, 'set free it carries it out, in ' .. tostring(took) .. ' ticks')

    local gun = place('uel0304', 'ARMY_1', 20, 5)
    local foe = place('ueb1101', 'ARMY_2', 20, 55)
    foe:SetCanTakeDamage(false)
    took = within(600, function() return not gun:IsMobile() end)
    gate.row(took, 'artillery with something to shoot at unpacks, after ' .. tostring(took) .. ' ticks')
    WaitTicks(100)
    from = { gun:GetPosition()[1], 0, gun:GetPosition()[3] }
    IssueMove({ gun }, spot(40, 5))
    local crept = 0
    took = within(600, function()
        if gun:IsMobile() then return true end
        crept = math.max(crept, far(gun, from))
    end)
    gate.row(took and took > 0 and crept < 0.01, 'sent away it packs first: moved ' .. crept .. ' in the ' .. tostring(took) .. ' ticks')
    local again = false
    took = within(600, function()
        again = again or not gun:IsMobile()
        return orders(gun) == 0
    end)
    gate.row(took and far(gun, spot(40, 5)) < 2 and not again,
        'then goes there without unpacking on the way: ' .. far(gun, spot(40, 5)) .. ' from it after ' .. tostring(took) .. ' ticks')
    gate.row(within(600, function() return not gun:IsMobile() end), 'and unpacks there')

    -- What a transport sets down is immobile until it is on the ground.
    local plane = place('uea0107', 'ARMY_1', 40, 40)
    local cargo = place('uel0201', 'ARMY_1', 45, 40)
    WaitTicks(5)
    IssueTransportLoad({ cargo }, plane)
    local aboard = within(500, function() return cargo:IsUnitState('Attached') end)
    IssueTransportUnload({ plane }, spot(30, 30))
    local down = within(500, function() return not cargo:IsUnitState('Attached') end)
    IssueMove({ cargo }, spot(20, 30))
    took = within(400, function() return far(cargo, spot(20, 30)) < 1.5 end)
    gate.row(aboard and down and took, 'a tank set down by a transport drives off: ' .. tostring(took) .. ' ticks')
    gate.done()
end)
