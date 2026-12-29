-- A reclaim leaves the reclaimer's own income alone. What the commander makes is the same, and
-- still arrives, during and after a reclaim, and what the reclaim brings in comes on top.
gate.want = 5
ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local sx, sz = brain:GetArmyStartPos()
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    local blueprint
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            blueprint = prop:GetBlueprint().BlueprintId
            break
        end
    end
    WaitTicks(60)
    local x, _, z = unpack(commander:GetPosition())
    local rock = CreatePropHPR(blueprint, x + 3, GetSurfaceHeight(x + 3, z), z, 0, 0, 0)
    rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 40, 0, 10 -- FAF's names
    rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 40, 0, 10 -- and vanilla's
    local function rates()
        return commander:GetProductionPerSecondMass(), commander:GetProductionPerSecondEnergy()
    end
    local function near(a, b) return math.abs(a - b) < 0.001 end
    local mass, energy = rates()
    local mass_income, energy_income = brain:GetEconomyIncome('MASS'), brain:GetEconomyIncome('ENERGY')
    gate.row(mass > 0 and energy > 0 and mass_income > 0 and energy_income > 0,
        'the commander makes ' .. mass .. ' mass and ' .. energy .. ' energy a second')

    IssueClearCommands({ commander })
    IssueReclaim({ commander }, rock)
    WaitTicks(20)
    local m, e = rates()
    gate.row(commander:IsUnitState('Reclaiming') and near(m, mass) and near(e, energy),
        'while it reclaims its own rates read ' .. m .. ' and ' .. e)
    gate.row(brain:GetEconomyIncome('MASS') > mass_income + 0.001
        and near(brain:GetEconomyIncome('ENERGY'), energy_income),
        'the mass comes on top: ' .. mass_income .. ' -> ' .. brain:GetEconomyIncome('MASS') .. ', energy unchanged')

    for _ = 1, 1000 do
        if rock:BeenDestroyed() then break end
        WaitTicks(1)
    end
    WaitTicks(3)
    m, e = rates()
    gate.row(rock:BeenDestroyed() and near(m, mass) and near(e, energy),
        'after it (gone=' .. tostring(rock:BeenDestroyed()) .. ') they read ' .. m .. ' and ' .. e)
    gate.row(near(brain:GetEconomyIncome('MASS'), mass_income) and near(brain:GetEconomyIncome('ENERGY'), energy_income),
        'the army earns what it did: ' .. brain:GetEconomyIncome('MASS') .. ' and ' .. brain:GetEconomyIncome('ENERGY'))
    gate.done()
end)
