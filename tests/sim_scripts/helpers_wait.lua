-- A factory that is paused takes its share of the list it helps with all the same, and
-- begins it when it may go on: what takes one does not ask after the pause (exe
-- 0x006192c0..0x006195b5), what begins it does (0x0060131b).
--
-- And what FAF hangs on a Fatboy is a factory like any other that cannot move
-- (0x0061819a): it is helped, and it helps.
gate.want = 0
gate.ticks = 6000
local function row(ok, text)
    gate.want = gate.want + 1
    gate.row(ok, text)
end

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
            if good and not (GetUnitsInRect(Rect(x, z, x + size, z + size)) or {})[1] then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(64)
    local brain = ArmyBrains[1]
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 2000)
            brain:GiveResource('ENERGY', 20000)
            WaitTicks(5)
        end
    end)
    WaitTicks(30)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx + 0.5, GetSurfaceHeight(x + dx, z + dz), z + dz + 0.5, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function left(unit) return table.getn(unit:GetCommandQueue()) end
    local function done(unit) return unit.UnitBeingBuilt and unit.UnitBeingBuilt:GetFractionComplete() or -1 end

    local one, two = place('ueb0101', 10, 10), place('ueb0101', 10, 30)
    WaitTicks(5)
    one:SetBuildRate(0.01)
    two:SetPaused(true)
    IssueFactoryAssist({ two }, one)
    for _ = 1, 4 do IssueBuildFactory({ one }, 'uel0201', 1) end
    local full = left(one)
    row(within(200, function() return left(one) < full end) and left(one) == full - 1,
        'paused, it has taken one of ' .. full .. ' from the list it helps with')
    WaitTicks(100)
    row(left(one) == full - 1 and not two.UnitBeingBuilt and not two:IsUnitState('Building'),
        'and neither begins it nor takes another')
    two:SetPaused(false)
    row(within(50, function() return done(two) > 0 end), 'it begins when it may go on')
    two:SetPaused(true)
    WaitTicks(3)
    local held = done(two)
    WaitTicks(50)
    row(held > 0 and done(two) == held and left(one) == full - 1, 'and paused at it, it waits at ' .. held)
    one:Destroy()
    two:Destroy()

    local ship = place('uel0401', 40, 20)
    WaitTicks(12)
    local inner = ship.ExternalFactory
    if inner then
        local hall = place('ueb0101', 10, 50)
        WaitTicks(5)
        for i, pair in { { inner, hall }, { hall, inner } } do
            local leader, helper = unpack(pair)
            local what = i == 1 and 'a Fatboy\'s factory is helped' or 'and helps'
            IssueClearCommands({ leader })
            IssueClearCommands({ helper })
            WaitTicks(60)
            leader:SetBuildRate(0.01)
            helper:SetBuildRate(20)
            IssueFactoryAssist({ helper }, leader)
            for _ = 1, 4 do IssueBuildFactory({ leader }, 'uel0201', 1) end
            local before = table.getn(brain:GetListOfUnits(categories.uel0201, false))
            local began = within(300, function() return left(leader) < 4 and done(helper) > 0 and done(leader) >= 0 end)
            local made = within(1500, function()
                local n = 0
                for _, tank in brain:GetListOfUnits(categories.uel0201, false) do
                    if tank:GetFractionComplete() == 1 and tank:GetParent() == tank then n = n + 1 end
                end
                return n >= 2 * i
            end)
            row(began and made and left(leader) < 3, what .. ': ' .. left(leader) .. ' of 4 are left to it, and two have driven off '
                .. (made or 'NOT') .. ' ticks later')
        end
    end
    gate.done()
end)
