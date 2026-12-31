-- brain:CanBuildPlatoon says no for a factory that is not finished, or whose first order is to
-- build (exe 0x00581700, 0x006ae7a0). The AI asks from inside OnStopBuild. There the order is still
-- in the list, so it is told no and asks again two seconds later. If it were told yes when a
-- script clears the list, its order would go with the rest, and nobody would ask again.
gate.want = 7
gate.ticks = 4000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = good and GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(40)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 45, z + 45)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    x, z = x + 15.5, z + 15.5
    WaitTicks(60) -- the commander arrives
    local factory = CreateUnitHPR('ueb0101', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    WaitTicks(5)
    factory:SetBuildRate(200)
    local template = { 'Test', '', { 'uel0201', 1, 1, 'Attack', 'None' } }
    local function can() return brain:CanBuildPlatoon(template, { factory }) and true or false end
    local inside
    local shipped = factory.OnStopBuild
    factory.OnStopBuild = function(self, built, order)
        inside = { can = can(), orders = table.getn(self:GetCommandQueue()), done = built:GetFractionComplete() }
        return shipped(self, built, order)
    end
    local function wait(test)
        for tick = 1, 600 do
            if test() then return tick end
            WaitTicks(1)
        end
    end

    gate.row(can(), 'it has nothing to do, and can build')
    brain:BuildPlatoon(template, { factory }, 1)
    WaitTicks(3)
    gate.row(factory:IsUnitState('Building') and not can(), 'at work it cannot')
    wait(function() return inside end)
    gate.row(inside and inside.done >= 1 and inside.orders == 1 and not inside.can,
        'inside OnStopBuild it cannot, with ' .. tostring(inside and inside.orders) .. ' order in the list')
    gate.row(wait(can), 'when that is rolled out it can')

    inside = nil
    factory:SetBuildRate(1)
    brain:BuildPlatoon(template, { factory }, 1)
    WaitTicks(5)
    IssueClearCommands({ factory })
    gate.row(inside and inside.done < 1 and not inside.can, 'broken off: inside OnStopBuild it cannot')
    WaitTicks(1)
    gate.row(can(), 'and then it can')

    factory:Destroy()
    WaitTicks(2)
    local worker = CreateUnitHPR('uel0105', 'ARMY_1', x + 8, GetSurfaceHeight(x + 8, z), z, 0, 0, 0)
    IssueBuildMobile({ worker }, { x, GetSurfaceHeight(x, z), z }, 'ueb0101', {})
    wait(function()
        factory = worker.UnitBeingBuilt
        return factory and not factory:IsDead()
    end)
    gate.row(factory and factory:GetFractionComplete() < 1 and not can(), 'one that is not finished cannot')
    gate.done()
end)
