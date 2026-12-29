-- A script's order goes only to the units that can carry it out: those that have its command
-- cap. A factory takes no Move, Guard or Patrol of its own (what it hands to its products is
-- another list), a guard may name a place, and of several builders the nearest one that can
-- build it gets the order.
gate.want = 14
gate.ticks = 900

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
    WaitTicks(30)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function length(unit) return table.getn(unit:GetCommandQueue()) end

    local tank = place('uel0201', 8.5, 8.5)
    local near, far = place('uel0105', 20.5, 40.5), place('uel0105', 8.5, 50.5)
    local hall, other = place('ueb0101', 30.5, 10.5), place('ueb0101', 48.5, 10.5)
    local hurt = place('uel0201', 48.5, 50.5)
    hurt:SetHealth(nil, hurt:GetMaxHealth() * 0.5)
    WaitTicks(5)

    IssueRepair({ tank }, hurt)
    gate.row(length(tank) == 0, 'a tank is not sent to repair: ' .. length(tank))
    IssueRepair({ tank, near }, hurt)
    gate.row(length(tank) == 0 and length(near) == 1, 'nor with an engineer, who goes: ' .. length(near))
    IssueClearCommands({ near })
    near:RemoveCommandCap('RULEUCC_Repair')
    IssueRepair({ near }, hurt)
    gate.row(length(near) == 0, 'and does not when a script took the cap away: ' .. length(near))
    near:AddCommandCap('RULEUCC_Repair')

    IssueBuildFactory({ hall }, 'uel0105', 2)
    local before = length(hall)
    IssueMove({ hall }, spot(30, 30))
    IssueAggressiveMove({ hall }, spot(30, 30))
    IssuePatrol({ hall }, spot(30, 30))
    IssueGuard({ hall }, tank)
    gate.row(length(hall) == before, 'a factory takes no order meant for what walks: ' .. before .. ' -> ' .. length(hall))
    IssueClearCommands({ hall })
    IssueGuard({ hall }, other)
    gate.row(length(hall) == 0, 'nor does IssueGuard make it help another: ' .. length(hall))
    IssueFactoryAssist({ hall, tank }, other)
    gate.row(length(hall) == 1 and length(tank) == 0, 'IssueFactoryAssist does, and only factories: ' .. length(hall) .. ', ' .. length(tank))
    IssueClearCommands({ hall })

    -- The tank is nearest, and builds nothing.
    IssueBuildMobile({ tank, far, near }, spot(16, 30), 'ueb1101', {})
    gate.row(length(tank) == 0 and length(near) == 1 and length(far) == 0,
        'the nearest builder builds: ' .. length(tank) .. ', ' .. length(near) .. ', ' .. length(far))
    IssueClearCommands({ near, far })
    IssueBuildMobile({ tank, hurt }, spot(16, 30), 'ueb1101', {})
    gate.row(length(tank) == 0 and length(hurt) == 0, 'and nobody where none can')
    -- FAF's scripts make this one out of the fifth argument, which FAF's engine has added.
    local all_build = rawget(_G, 'IssueBuildAllMobile')
        or function(units, at, id, layout) IssueBuildMobile(units, at, id, layout, true) end
    all_build({ near, far }, spot(16, 30), 'ueb1101', {})
    gate.row(length(near) == 1 and length(far) == 1, 'all of them when that is asked: ' .. length(near) .. ', ' .. length(far))
    IssueClearCommands({ near, far })

    -- A place to guard. It stays there, and the order stays.
    local post = spot(30, 40)
    IssueGuard({ tank }, post)
    gate.row(length(tank) == 1, 'a guard may name a place')
    local function away()
        local p = tank:GetPosition()
        return VDist2(p[1], p[3], post[1], post[3])
    end
    for _ = 1, 400 do
        if away() < 2 then break end
        WaitTicks(1)
    end
    gate.row(away() < 2, 'it goes there: ' .. away())
    WaitTicks(60)
    gate.row(length(tank) == 1 and away() < 2, 'and keeps watch: ' .. length(tank) .. ', ' .. away())
    gate.row(tank:IsUnitState('Guarding'), 'the script sees it guard')
    IssueClearCommands({ tank })
    IssueMove({ tank }, spot(20, 20))
    WaitTicks(60)
    gate.row(away() > 4, 'until it is told something else: ' .. away())
    gate.done()
end)
