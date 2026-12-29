-- A building may have platforms (Physics.RaisedPlatforms, four corners each: x, z and height),
-- and a unit stands on them as on ground (exe 0x006c8090, 0x00631a40). The heights that are
-- expected come from the blueprints of the mounted game.
gate.want = 5
gate.ticks = 12000

local CX, CZ, ground = 512, 512, 40

-- The height of the first platform over that point, evenly between its corners.
local function platform(id, x, z)
    local c = __blueprints[id].Physics.RaisedPlatforms
    for i = 0, table.getn(c) - 12, 12 do
        if x >= c[i + 1] and x <= c[i + 10] and z >= c[i + 2] and z <= c[i + 11] then
            local u, v = (x - c[i + 1]) / (c[i + 4] - c[i + 1]), (z - c[i + 2]) / (c[i + 8] - c[i + 2])
            local left, right = c[i + 3] + (c[i + 9] - c[i + 3]) * v, c[i + 6] + (c[i + 12] - c[i + 6]) * v
            return left + (right - left) * u
        end
    end
    return 0
end

-- Where a unit that looks along z stands: the mean of its four corners.
local function expected(id, bp, x, z)
    local sum = 0
    for _, a in { -0.5, 0.5 } do
        for _, b in { -0.5, 0.5 } do sum = sum + platform(id, x + a * bp.SizeX, z + b * bp.SizeZ) end
    end
    return sum / 4
end

local function clear()
    for _, u in GetUnitsInRect(Rect(CX - 60, CZ - 60, CX + 60, CZ + 60)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    WaitTicks(5)
end

ForkThread(function()
    WaitTicks(1)
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    for _, p in GetReclaimablesInRect(Rect(CX - 60, CZ - 60, CX + 60, CZ + 60)) or {} do p:Destroy() end
    FlattenMapRect(CX - 60, CZ - 60, 120, 120, ground)
    ArmyBrains[1]:GiveStorage('Energy', 1e8)
    ArmyBrains[1]:GiveStorage('Mass', 1e8)
    ArmyBrains[1]:GiveResource('Energy', 1e8)
    ArmyBrains[1]:GiveResource('Mass', 1e8)
    WaitTicks(3)

    -- One tank after another, on the pad, on its way down and beside the factory.
    for _, id in { 'ueb0101', 'uab0101', 'urb0101', 'xsb0101' } do
        CreateUnitHPR(id, 'ARMY_1', CX, ground, CZ, 0, 0, 0)
        local text, right, high = '', true, false
        for _, x in { 0, 0.6, 1.2, 1.8, 6 } do
            local tank = CreateUnitHPR('uel0201', 'ARMY_1', CX + x, ground, CZ, 0, 0, 0)
            tank:SetImmobile(true)
            WaitTicks(3)
            local p = tank:GetPosition()
            local is, want = p[2] - ground, expected(id, tank:GetBlueprint(), p[1] - CX, p[3] - CZ)
            text = text .. string.format(' %.2f (%.2f)', is, want)
            right = right and math.abs(is - want) < 0.03
            high = high or want > 0.1
            tank:Destroy()
            WaitTicks(1)
        end
        gate.row(right and high, id .. ', from its middle outwards, height and what its blueprint makes it:' .. text)
        clear()
    end

    -- What it has built goes down from there without a drop.
    local hall = CreateUnitHPR('ueb0101', 'ARMY_1', CX, ground, CZ, 0, 0, 0)
    hall:SetBuildRate(1000)
    WaitTicks(10)
    IssueBuildFactory({ hall }, 'uel0201', 1)
    local made
    for _ = 1, 400 do
        WaitTicks(1)
        for _, u in GetUnitsInRect(Rect(CX - 3, CZ - 3, CX + 3, CZ + 3)) or {} do
            if u:GetUnitId() == 'uel0201' then made = u end
        end
        if made and made:GetFractionComplete() == 1 and not made:IsUnitState('Attached') then break end
    end
    local first, drop, last = nil, 0, nil
    for _ = 1, 60 do
        local h = made:GetPosition()[2] - ground
        first = first or h
        if last then drop = math.max(drop, last - h) end
        last = h
        WaitTicks(1)
    end
    gate.row(first > 0.3 and last < 0.05 and drop < 0.2,
        string.format('a new tank begins %.2f up and ends at %.2f, by %.2f a tick at most', first, last, drop))
    gate.done()
end)
