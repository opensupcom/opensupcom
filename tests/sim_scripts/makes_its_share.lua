-- What a unit makes goes by its share of what it asks for (exe 0x006b1592, 0x006b1769), mass
-- and energy, but for a NaturalProducer. The scripts of an extractor that is upgraded know that
-- and divide by the share.
gate.want = 10
gate.ticks = 4000

ForkThread(function()
    WaitTicks(60)
    local brain = ArmyBrains[1]
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    commander:SetProductionActive(false)
    brain:GiveStorage('ENERGY', 1e7)
    local sx, sz = brain:GetArmyStartPos()
    local x, z
    for d = 14, 60, 2 do
        if not x and brain:CanBuildStructureAt('ueb1104', { sx + d, 0, sz + 21 }) then x, z = sx + d, sz + 21 end
    end
    local function place(id, dx) return CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z), z, 0, 0, 0) end
    -- What comes in a second, over `ticks`, with nothing in store of what is short.
    -- What is given to it comes in as well, and is not counted.
    local function income(kind, ticks, short)
        local sum = 0
        for _ = 1, ticks do
            local gift = { MASS = 0, ENERGY = 0 }
            for _, name in { 'MASS', 'ENERGY' } do
                if name == short then
                    brain:TakeResource(name, 1e9)
                elseif brain:GetEconomyStored(name) < 500 then
                    gift[name] = 500
                    brain:GiveResource(name, 500)
                end
            end
            WaitTicks(1)
            sum = sum + (brain:GetEconomyIncome(kind) - gift[kind]) * 10
        end
        return sum / ticks
    end
    local function near(a, b) return math.abs(a - b) < 0.03 * b end

    local extractor = place('ueb1103', 0)
    income('MASS', 20)
    local own = __blueprints.ueb1103.Economy.ProductionPerSecondMass
    local alone = income('MASS', 20)
    gate.row(near(alone, own), 'an extractor makes ' .. alone .. ' a second, its blueprint says ' .. own)
    IssueUpgrade({ extractor }, 'ueb1202')
    income('MASS', 10)
    -- So fast that the upgrade asks for twice what the extractor makes.
    extractor:SetBuildRate(extractor:GetBuildRate() * 2 * own / extractor:GetConsumptionPerSecondMass())
    IssueClearCommands({ extractor })
    WaitTicks(5)
    IssueUpgrade({ extractor }, 'ueb1202')
    income('MASS', 20)
    local asks = extractor:GetConsumptionPerSecondMass()
    local rich = income('MASS', 20)
    gate.row(near(asks, 2 * own) and near(rich, own), 'while it is upgraded, for ' .. asks .. ' a second, and there is mass enough: ' .. rich)
    -- With none in store, in an army that has other income and asks for twice what there is.
    -- (Alone, vanilla's extractor swings about it: it divides by the share of a beat before.)
    local rest = 10 * own
    commander:SetProductionPerSecondMass(rest)
    commander:SetProductionActive(true)
    commander:SetConsumptionPerSecondMass(2 * rest)
    commander:SetConsumptionActive(true)
    income('MASS', 60, 'MASS')
    local poor = income('MASS', 40, 'MASS') - rest
    local share = extractor:GetResourceConsumed()
    gate.row(near(share, 0.5) and near(poor, own), 'and with none in store, at a share of ' .. share .. ': ' .. poor
        .. ', where its script says ' .. extractor:GetProductionPerSecondMass())
    commander:SetConsumptionActive(false)
    commander:SetProductionActive(false)
    -- With nothing at all to be had its script divides by nothing, and that must not last.
    for _ = 1, 40 do
        brain:TakeResource('MASS', 1e9)
        brain:TakeResource('ENERGY', 1e9)
        WaitTicks(1)
    end
    local nothing, says = brain:GetEconomyIncome('MASS'), extractor:GetProductionPerSecondMass()
    local stored = brain:GetEconomyStored('MASS')
    income('MASS', 20)
    local again = income('MASS', 20)
    gate.row(nothing == 0 and stored < 1 and near(again, own), 'without any energy or mass it makes ' .. nothing .. ', where its script says '
        .. says .. ', and with both again ' .. again)
    -- Nor does a rate that is no number, or without an end, whatever share it has.
    commander:SetProductionPerSecondMass(1 / 0)
    commander:SetProductionPerSecondEnergy(0 / 0)
    commander:SetProductionActive(true)
    WaitTicks(3)
    local endless, stays = brain:GetEconomyIncome('MASS') * 10, brain:GetEconomyStored('ENERGY')
    commander:SetProductionActive(false)
    gate.row(near(endless, own) and stays > 0, 'a rate without an end counts for nothing: ' .. endless .. ' comes in')
    -- And nobody asks for less than nothing (0x006d0969, 0x006d0b09).
    commander:SetConsumptionPerSecondMass(-5)
    commander:SetConsumptionPerSecondEnergy(-50)
    gate.row(commander:GetConsumptionPerSecondMass() == 0 and commander:GetConsumptionPerSecondEnergy() == 0, 'to ask for less than nothing is to ask for nothing')
    extractor:Destroy()
    WaitTicks(5)

    -- A fabricator with half the energy it asks for, which the commander makes.
    local fabricator = place('ueb1104', 0)
    if brain.RemoveEnergyExcessUnit then -- FAF's army switches it off when energy runs low
        brain:RemoveEnergyExcessUnit(fabricator)
        fabricator:SetMaintenanceConsumptionActive()
        fabricator:SetProductionActive(true)
    end
    income('MASS', 20)
    local all = income('MASS', 10)
    commander:SetProductionPerSecondMass(0)
    commander:SetProductionPerSecondEnergy(fabricator:GetConsumptionPerSecondEnergy() / 2)
    commander:SetProductionActive(true)
    income('MASS', 20, 'ENERGY')
    local half = income('MASS', 20, 'ENERGY')
    gate.row(all > 0 and near(half, all / 2), 'a fabricator makes ' .. all .. ' a second, and ' .. half .. ' at a share of ' .. fabricator:GetResourceConsumed())
    -- And without any it makes nothing; when it is off it asks for nothing.
    commander:SetProductionActive(false)
    income('MASS', 20, 'ENERGY')
    local none = income('MASS', 20, 'ENERGY')
    gate.row(none == 0, 'and ' .. none .. ' without energy')
    fabricator:Destroy()
    WaitTicks(5)

    -- A commander is a natural producer, whatever it asks for and does not get.
    commander:SetProductionPerSecondMass(3)
    commander:SetProductionPerSecondEnergy(50)
    commander:SetProductionActive(true)
    commander:SetConsumptionPerSecondMass(300)
    commander:SetConsumptionPerSecondEnergy(0)
    commander:SetConsumptionActive(true)
    income('MASS', 20, 'MASS')
    local mass = income('MASS', 10, 'MASS')
    gate.row(__blueprints[commander:GetUnitId()].Economy.NaturalProducer and near(mass, 3) and commander:GetResourceConsumed() < 0.02,
        'a commander makes its ' .. mass .. ' at a share of ' .. commander:GetResourceConsumed())
    -- Another unit does not, and its energy goes the same way.
    local plant = place('ueb1101', 6)
    commander:SetProductionPerSecondEnergy(0)
    commander:SetConsumptionActive(false)
    income('ENERGY', 20)
    local full = income('ENERGY', 10)
    plant:SetConsumptionPerSecondMass(6)
    plant:SetConsumptionActive(true)
    income('ENERGY', 20, 'MASS')
    local less = income('ENERGY', 10, 'MASS')
    gate.row(full > 0 and near(less, full / 2), 'a generator that asks for mass and gets half makes ' .. less .. ' energy of ' .. full)
    gate.done()
end)
