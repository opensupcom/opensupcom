-- A factory that is itself still being built takes orders for units and keeps them, but begins
-- the first when it is finished. Nothing else that is being built takes orders at all. No
-- script asks, so the engine must.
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
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    commander:SetProductionPerSecondEnergy(5000)
    commander:SetProductionPerSecondMass(500)
    commander:SetProductionActive(true)

    local mason = CreateUnitHPR('uel0001', 'ARMY_1', x + 30.5, GetSurfaceHeight(x + 30, z + 15), z + 15.5, 0, 0, 0)
    WaitTicks(3)
    IssueBuildMobile({ mason }, { x + 15.5, 0, z + 15.5 }, 'ueb0101', {})
    for _ = 1, 600 do
        if mason.UnitBeingBuilt and mason.UnitBeingBuilt:GetFractionComplete() > 0.4 then break end
        WaitTicks(1)
    end
    local hall = mason.UnitBeingBuilt
    IssueClearCommands({ mason })
    WaitTicks(3)
    local share = hall:GetFractionComplete()
    gate.row(share > 0.4 and share < 1, 'a factory left unfinished at ' .. share)
    IssueBuildFactory({ hall }, 'uel0105', 1)
    WaitTicks(200)
    gate.row(table.getn(hall:GetCommandQueue()) == 1, 'it takes an order')
    gate.row(not hall.UnitBeingBuilt and not hall:IsUnitState('Building')
        and brain:GetCurrentUnits(categories.uel0105) == 0, 'and does not begin it')

    IssueRepair({ mason }, hall)
    for _ = 1, 900 do
        if hall:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    WaitTicks(5)
    gate.row(hall:GetFractionComplete() == 1, 'the builder comes back and finishes it')
    for _ = 1, 100 do
        if hall.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local product = hall.UnitBeingBuilt
    gate.row(product and hall:IsUnitState('Building'), 'then it begins the order it kept')
    WaitTicks(20)
    local before = product and product:GetFractionComplete() or 1
    if product then IssueMove({ product }, { x + 35, 0, z + 35 }) end
    gate.row(before < 1 and table.getn(product:GetCommandQueue()) == 0, 'what it is making takes no order at ' .. before)
    for _ = 1, 900 do
        if brain:GetCurrentUnits(categories.uel0105) == 1 and product:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    WaitTicks(100)
    IssueClearCommands({ product })
    IssueMove({ product }, { x + 35, 0, z + 35 })
    gate.row(table.getn(product:GetCommandQueue()) == 1, 'and does when it is finished')
    gate.done()
end)
