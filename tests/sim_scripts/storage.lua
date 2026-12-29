-- An army's storage is what its units hold and what GiveStorage gave it, nothing else. Each
-- GiveStorage says anew what the army itself has.
gate.want = 7
gate.ticks = 300

ForkThread(function()
    WaitTicks(20)
    local brain = ArmyBrains[1]
    -- The most that fits, and what the units' blueprints say.
    local function room(kind)
        brain:GiveResource(kind, 1)
        return brain:GetEconomyStored(kind) / brain:GetEconomyStoredRatio(kind)
    end
    local function held(field)
        local sum = 0
        for _, unit in brain:GetListOfUnits(categories.ALLUNITS, false) do
            sum = sum + (unit:GetBlueprint().Economy[field] or 0)
        end
        return sum
    end
    local function same(a, b) return math.abs(a - b) < 0.5 end
    local mass, energy = held('StorageMass'), held('StorageEnergy')

    gate.row(mass > 0 and same(room('MASS'), mass), 'mass: units hold ' .. mass .. ', the army has room for ' .. room('MASS'))
    brain:GiveStorage('Energy', 700)
    gate.row(same(room('ENERGY'), energy + 700), 'given 700 energy, at once: ' .. energy .. ' -> ' .. room('ENERGY'))
    WaitTicks(5)
    gate.row(same(room('ENERGY'), energy + 700), 'and it stays: ' .. room('ENERGY'))
    brain:GiveStorage('ENERGY', 300)
    WaitTicks(5)
    gate.row(same(room('ENERGY'), energy + 300), 'given 300 after that, it has 300: ' .. room('ENERGY'))
    brain:GiveStorage('MASS', 500)
    WaitTicks(5)
    gate.row(same(room('MASS'), mass + 500), 'given 500 mass: ' .. mass .. ' -> ' .. room('MASS'))
    gate.row(same(room('ENERGY'), energy), 'and the energy given before is gone: ' .. room('ENERGY'))
    local at = brain:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local store = CreateUnitHPR('ueb1106', 'ARMY_1', at[1] + 20, at[2], at[3] + 20, 0, 0, 0)
    WaitTicks(5)
    gate.row(same(room('MASS'), mass + 500 + store:GetBlueprint().Economy.StorageMass), 'a mass storage adds its own: ' .. room('MASS'))
    gate.done()
end)
