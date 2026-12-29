-- A mass fabricator works while there is energy enough. FAF's army decides which of them do, by
-- how much its stores hold (Economy_MaxStorage_Energy).
gate.want = 3
gate.ticks = 2000

ForkThread(function()
    WaitTicks(30)
    local brain = ArmyBrains[1]
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    commander:SetProductionActive(false)
    brain:GiveStorage('ENERGY', 50000)
    local function fill() brain:GiveResource('ENERGY', 50000) end
    fill()
    WaitTicks(5)
    local sx, sz = brain:GetArmyStartPos()
    local x, z
    for d = 14, 60, 2 do
        if not x and brain:CanBuildStructureAt('ueb1104', { sx + d, 0, sz + 21 }) then x, z = sx + d, sz + 21 end
    end
    local without = brain:GetEconomyIncome('MASS') * 10
    local fabricator = CreateUnitHPR('ueb1104', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    local makes = __blueprints.ueb1104.Economy.ProductionPerSecondMass
    local function income()
        WaitTicks(40)
        return brain:GetEconomyIncome('MASS') * 10 - without
    end
    local with = income()
    gate.row(math.abs(with - makes) < 0.01, 'with energy in store it makes ' .. with .. ' of ' .. makes .. ' a second')
    brain:TakeResource('ENERGY', 1e9)
    with = income()
    gate.row(math.abs(with) < 0.01, 'without any it makes ' .. with)
    fill()
    with = income()
    gate.row(math.abs(with - makes) < 0.01, 'and when there is some again ' .. with)
    gate.done()
end)
