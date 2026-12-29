-- FAF lets one give a building that is still being built its next order, the upgrade above all
-- (hooks/BuildUnit.cpp, category CQUEMOV): it keeps the order and begins it when it is
-- finished. Vanilla refuses it (exe 0x006f6545).
gate.want = 7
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
    local brain = ArmyBrains[1]
    local x, z = site(40)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 45, z + 45)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 1000)
            brain:GiveResource('ENERGY', 9000)
            WaitTicks(5)
        end
    end)
    WaitTicks(30)
    local mason = CreateUnitHPR('uel0105', 'ARMY_1', x + 22.5, GetSurfaceHeight(x + 28, z + 15), z + 15.5, 0, 0, 0)
    local faf = mason.Blueprint ~= nil
    WaitTicks(3)

    -- Builds one to beyond a tenth, stops, and answers with it.
    local function begin(bp, dx, dz)
        IssueBuildMobile({ mason }, { x + dx, 0, z + dz }, bp, {})
        local unit
        for _ = 1, 600 do
            unit = mason.UnitBeingBuilt
            if unit and unit:GetUnitId() == bp and unit:GetFractionComplete() > 0.1 then break end
            WaitTicks(1)
        end
        IssueClearCommands({ mason })
        WaitTicks(2)
        return unit
    end
    local function finish(unit)
        IssueRepair({ mason }, unit)
        for _ = 1, 900 do
            if unit:GetFractionComplete() == 1 then break end
            WaitTicks(1)
        end
    end

    local radar = begin('ueb3101', 15.5, 15.5)
    gate.row(radar and radar:GetFractionComplete() < 1, 'a radar left unfinished at ' .. radar:GetFractionComplete())
    IssueUpgrade({ radar }, 'ueb3201')
    WaitTicks(10)
    gate.row(table.getn(radar:GetCommandQueue()) == (faf and 1 or 0),
        'the order to upgrade it: ' .. table.getn(radar:GetCommandQueue()) .. (faf and ', FAF' or ', vanilla'))
    gate.row(not radar.UnitBeingBuilt and not radar:IsUnitState('Upgrading'), 'and it does not begin')
    finish(radar)
    gate.row(radar:GetFractionComplete() == 1, 'the builder finishes it')
    WaitTicks(20)
    gate.row(radar:IsUnitState('Upgrading') == faf, faf and 'then it upgrades' or 'it stays what it is')

    local store = begin('ueb1106', 15.5, 25.5)
    IssueUpgrade({ store }, 'ueb1106')
    WaitTicks(3)
    gate.row(store and store:GetFractionComplete() < 1 and table.getn(store:GetCommandQueue()) == 0,
        'a building without the category takes none, in either game')
    for _ = 1, 1500 do
        if not faf or brain:GetCurrentUnits(categories.ueb3201) == 1 and radar:BeenDestroyed() then break end
        WaitTicks(1)
    end
    gate.row(brain:GetCurrentUnits(categories.ueb3201) == (faf and 1 or 0), 'the better radar stands: ' ..
        brain:GetCurrentUnits(categories.ueb3201))
    gate.done()
end)
