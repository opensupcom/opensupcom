-- What a queue does with an order. A point added to a patrol that is under way goes to the end
-- of the round, a patrol of one point ends there, a blocked queue begins nothing, and an order
-- a unit cannot have changes nothing.
gate.want = 15
gate.ticks = 2500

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
    local x, z = site(70)
    WaitTicks(30)
    local function place(bp, dx, dz, army)
        return CreateUnitHPR(bp, army or 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function length(unit) return table.getn(unit:GetCommandQueue()) end
    local function away(unit, p)
        local q = unit:GetPosition()
        return VDist2(q[1], q[3], p[1], p[3])
    end

    -- Four corners. The fourth is added when the first is behind it.
    local corners = { spot(10, 20), spot(25, 20), spot(25, 35), spot(10, 35) }
    local function names(unit)
        local s = ''
        for _, order in unit:GetCommandQueue() do
            for i, p in corners do
                if math.abs(order.x - p[1]) + math.abs(order.z - p[3]) < 0.01 then s = s .. i end
            end
        end
        return s
    end
    local tank = place('uel0201', 10, 10)
    WaitTicks(5)
    for i = 1, 3 do IssuePatrol({ tank }, corners[i]) end
    gate.row(names(tank) == '123', 'three points: ' .. names(tank))
    for _ = 1, 300 do
        if names(tank) ~= '123' then break end
        WaitTicks(1)
    end
    gate.row(names(tank) == '231', 'the first is reached and goes to the back: ' .. names(tank))
    IssuePatrol({ tank }, corners[4])
    gate.row(names(tank) == '2341', 'a fourth goes before it, to the end of the round: ' .. names(tank))
    local rounds = { names(tank) }
    for _ = 1, 700 do
        if names(tank) ~= rounds[table.getn(rounds)] then table.insert(rounds, names(tank)) end
        if table.getn(rounds) == 5 then break end
        WaitTicks(1)
    end
    gate.row(table.concat(rounds, ' ') == '2341 3412 4123 1234 2341', 'and it goes round so: ' .. table.concat(rounds, ' '))
    IssueClearCommands({ tank })
    IssuePatrol({ tank }, corners[3])
    for _ = 1, 300 do
        if length(tank) == 0 then break end
        WaitTicks(1)
    end
    gate.row(length(tank) == 0 and away(tank, corners[3]) < 3, 'a patrol of one point ends there: ' .. away(tank, corners[3]))
    tank:Destroy()

    -- SetBlockCommandQueue: what is under way goes on, the next waits.
    local walker = place('uel0201', 10, 50)
    WaitTicks(5)
    local near, far = spot(24, 50), spot(50, 50)
    IssueMove({ walker }, near)
    WaitTicks(5)
    walker:SetBlockCommandQueue(true)
    IssueMove({ walker }, far)
    for _ = 1, 200 do
        if length(walker) == 1 then break end
        WaitTicks(1)
    end
    gate.row(length(walker) == 1 and away(walker, near) < 3, 'a blocked unit ends the move it is on: ' .. away(walker, near))
    WaitTicks(40)
    gate.row(length(walker) == 1 and away(walker, near) < 3, 'and does not begin the next: ' .. away(walker, near))
    walker:SetBlockCommandQueue(false)
    WaitTicks(60)
    gate.row(away(walker, near) > 5, 'until it is let go: ' .. away(walker, near))
    IssueClearCommands({ walker })

    -- Orders a unit cannot have.
    local worker = place('uel0105', 40, 10)
    local friend, foe = place('uel0201', 46, 10), place('ueb1101', 60, 10, 'ARMY_2')
    local plane = place('uea0101', 40, 30)
    local depth = place('ueb1101', 60, 30)
    friend:SetHealth(nil, 10)
    WaitTicks(5)
    IssueRepair({ worker }, foe)
    gate.row(length(worker) == 0, 'no repair for an enemy: ' .. length(worker))
    IssueCapture({ worker }, friend)
    gate.row(length(worker) == 0, 'no capture of one\'s own: ' .. length(worker))
    foe:SetCapturable(false)
    IssueCapture({ worker }, foe)
    gate.row(length(worker) == 0, 'nor of what cannot be captured: ' .. length(worker))
    foe:SetCapturable(true)
    IssueCapture({ worker }, foe)
    gate.row(length(worker) == 1, 'but else: ' .. length(worker))
    IssueClearCommands({ worker })
    IssueGuard({ worker }, worker)
    IssueReclaim({ worker }, plane)
    gate.row(length(worker) == 0, 'none guards itself, and what flies is not reclaimed: ' .. length(worker))
    IssueGuard({ friend }, worker)
    WaitTicks(2)
    IssueGuard({ worker }, friend)
    gate.row(length(friend) == 1 and length(worker) == 0, 'two do not guard each other: ' .. length(worker))
    IssueDive({ friend })
    IssueUpgrade({ depth }, 'ueb1202')
    IssueUpgrade({ depth }, 'ueb1202')
    gate.row(length(friend) == 1 and length(depth) == 1, 'no dive for a tank, one upgrade is enough: ' .. length(friend) .. ', ' .. length(depth))
    gate.done()
end)
