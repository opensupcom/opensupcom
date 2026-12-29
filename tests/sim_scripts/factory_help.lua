-- A factory that is told to help another builds from that one's list and sends what it built
-- where the other sends its own (exe 0x006192c0). What stands in its own list comes first, and
-- the last unit of the other's is the other's.
gate.want = 11
gate.ticks = 5000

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
    local brain = ArmyBrains[1]
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 1000)
            brain:GiveResource('ENERGY', 5000)
            WaitTicks(5)
        end
    end)
    WaitTicks(30)
    local function hall(dx, dz)
        return CreateUnitHPR('ueb0101', 'ARMY_1', x + dx + 0.5, GetSurfaceHeight(x + dx, z + dz), z + dz + 0.5, 0, 0, 0)
    end
    local one, two = hall(12, 12), hall(12, 40)
    local rally = { x + 62, GetSurfaceHeight(x + 62, z + 26), z + 26 }
    IssueClearFactoryCommands({ one, two })
    IssueFactoryRallyPoint({ one }, rally)
    IssueFactoryRallyPoint({ two }, { x + 34, GetSurfaceHeight(x + 34, z + 66), z + 66 })
    WaitTicks(5)

    local made = { {}, {} }
    ForkThread(function()
        while true do
            for i, factory in { one, two } do
                local unit = factory.UnitBeingBuilt
                if unit and not unit.Dead and not unit.counted and unit:GetFractionComplete() == 1 then
                    unit.counted = true
                    table.insert(made[i], unit)
                end
            end
            WaitTicks(1)
        end
    end)
    local function until_made(n)
        for _ = 1, 1500 do
            if table.getn(made[1]) + table.getn(made[2]) >= n then break end
            WaitTicks(1)
        end
        return table.getn(made[1]) + table.getn(made[2])
    end

    IssueBuildFactory({ one }, 'uel0201', 4)
    IssueFactoryAssist({ two }, one)
    WaitTicks(12)
    gate.row(two:IsUnitState('Building') and two:IsUnitState('Guarding') and two:GetGuardedUnit() == one,
        'it builds, and still helps')
    gate.row(table.getn(one:GetCommandQueue()) == 3, 'what it builds is off the other\'s list: ' .. table.getn(one:GetCommandQueue()))
    gate.row(until_made(4) == 4, 'four tanks')
    gate.row(table.getn(made[1]) == 2 and table.getn(made[2]) == 2,
        'two each: ' .. table.getn(made[1]) .. ' and ' .. table.getn(made[2]))
    WaitTicks(260)
    local far = 0
    for _, unit in made[2] do
        local p = unit:GetPosition()
        far = math.max(far, VDist2(p[1], p[3], rally[1], rally[3]))
    end
    gate.row(table.getn(made[2]) > 0 and far < 10, 'its tanks are where the other sends them, ' .. far .. ' from there')
    gate.row(not two:IsUnitState('Building') and two:IsUnitState('Guarding'), 'then it waits')

    IssueBuildFactory({ one }, 'uel0201', 1)
    WaitTicks(40)
    gate.row(one:IsUnitState('Building') and not two:IsUnitState('Building'), 'the last one is the other\'s own')

    made = { {}, {} }
    IssueBuildFactory({ two }, 'uel0105', 1)
    IssueBuildFactory({ one }, 'uel0201', 3)
    WaitTicks(12)
    local first = two.UnitBeingBuilt
    gate.row(two:IsUnitState('Building') and first and first:GetUnitId() == 'uel0105', 'its own list comes first')
    gate.row(until_made(5) == 5, 'all five are built: ' .. table.getn(made[1]) + table.getn(made[2]))
    local queue = two:GetCommandQueue()
    gate.row(table.getn(queue) == 1 and two:GetGuardedUnit() == one, 'and nothing is left but to help')
    IssueClearCommands({ two })
    IssueBuildFactory({ one }, 'uel0201', 3)
    WaitTicks(40)
    gate.row(one:IsUnitState('Building') and not two:IsUnitState('Building'), 'told to stop, it helps no longer')
    gate.done()
end)
