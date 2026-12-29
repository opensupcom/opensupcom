-- What an army is told of its economy. GetEconomyTrend is what comes in without what was used,
-- not without what was asked for (exe 0x005968b6): an army that is short and spends all it gets
-- stands still, however much more it wants. So the trend is what the store moves by. The stat
-- Economy_Trend_* is the other number: what is made, reclaimed not counted, without what is
-- asked for, a second (0x00779fe3).
gate.want = 11
gate.ticks = 4000

ForkThread(function()
    WaitTicks(30)
    local brain = ArmyBrains[1]
    local sx, sz = brain:GetArmyStartPos()
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    brain:GiveStorage('ENERGY', 50000)
    local function near(a, b) return math.abs(a - b) <= 0.02 + math.abs(b) * 0.001 end
    local function stat(name) return brain:GetArmyStat(name, 0).Value end
    local function place(id, dx, dz)
        local x, z = sx + dx, sz + dz
        return CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    local function set(kind, amount)
        brain:TakeResource(kind, 1e9)
        if amount > 0 then brain:GiveResource(kind, amount) end
    end
    local function read(kind)
        return { income = brain:GetEconomyIncome(kind), asked = brain:GetEconomyRequested(kind),
            used = brain:GetEconomyUsage(kind), trend = brain:GetEconomyTrend(kind), stored = brain:GetEconomyStored(kind) }
    end
    local function say(r)
        return string.format('%.3f in, %.3f asked for, %.3f used, trend %.3f, %.1f in store',
            r.income, r.asked, r.used, r.trend, r.stored)
    end
    -- Twenty ticks: is the trend what the store moved by, on each of them?
    local function follow(kind)
        local last, off = read(kind), 0
        for _ = 1, 20 do
            WaitTicks(1)
            local now = read(kind)
            off = math.max(off, math.abs(now.stored - last.stored - now.trend))
            last = now
        end
        return off < 0.02, last, ', the store moved otherwise by at most ' .. off
    end

    -- Plenty: what is asked for is used.
    local maker = place('uel0105', 14, 14)
    set('MASS', 600)
    set('ENERGY', 20000)
    WaitTicks(5)
    local x, z
    for d = 0, 40, 2 do
        if not x and brain:CanBuildStructureAt('ueb0101', { sx + 20 + d, 0, sz + 20 }) then x, z = sx + 20 + d, sz + 20 end
    end
    IssueBuildMobile({ maker, commander }, { x, GetSurfaceHeight(x, z), z }, 'ueb0101', {})
    for _ = 1, 300 do
        if maker:IsUnitState('Building') and brain:GetEconomyRequested('MASS') > 0 then break end
        WaitTicks(1)
    end
    IssueClearCommands({ commander })
    IssueGuard({ commander }, maker)
    WaitTicks(40)
    local moved, r, text = follow('MASS')
    gate.row(moved and r.asked > r.income, 'plenty of mass: ' .. say(r) .. text)
    gate.row(near(r.used, r.asked) and near(r.trend, r.income - r.asked), 'all that is asked for is used')

    -- Short of mass.
    set('MASS', 0)
    WaitTicks(5)
    moved, r, text = follow('MASS')
    gate.row(moved and r.stored < 0.1 and r.asked > r.income * 1.5, 'short of mass: ' .. say(r) .. text)
    gate.row(near(r.trend, 0) and near(r.used, r.income), 'it uses what comes in and stands still')
    gate.row(near(stat('Economy_Trend_Mass'), (r.income - r.asked) * 10) and stat('Economy_Trend_Mass') < -0.1,
        'the stat says what is missing, ' .. stat('Economy_Trend_Mass') .. ' a second')
    local energy = read('ENERGY')
    gate.row(energy.used < energy.asked * 0.9 and near(energy.trend, energy.income - energy.used),
        'and of the energy, which there is, no more is used than the mass allows: ' .. say(energy))
    maker:Destroy()
    IssueClearCommands({ commander })
    WaitTicks(5)

    -- What is reclaimed comes in like the rest.
    local blueprint
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            blueprint = prop:GetBlueprint().BlueprintId
            break
        end
    end
    local usual, made = read('MASS'), stat('Economy_Trend_Mass')
    local cx, _, cz = unpack(commander:GetPosition())
    local rock = CreatePropHPR(blueprint, cx + 3, GetSurfaceHeight(cx + 3, cz), cz, 0, 0, 0)
    rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 400, 0, 10 -- FAF's names
    rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 400, 0, 10 -- and vanilla's
    IssueReclaim({ commander }, rock)
    for _ = 1, 100 do
        WaitTicks(1)
        if brain:GetEconomyIncome('MASS') > usual.income + 0.1 then break end
    end
    WaitTicks(3)
    moved, r, text = follow('MASS')
    gate.row(moved and r.income > usual.income + 0.1 and near(r.trend - usual.trend, r.income - usual.income),
        'reclaiming: ' .. say(r) .. text .. ', before ' .. say(usual))
    gate.row(near(stat('Economy_Trend_Mass'), made), 'the stat leaves it out: ' .. made .. ' and ' .. stat('Economy_Trend_Mass'))
    IssueClearCommands({ commander })
    if not rock:BeenDestroyed() then rock:Destroy() end

    -- Short of energy, and it is asked for alone. What was used is reckoned by sums, those
    -- who ask for one thing by the fraction of the thing that is not short (exe 0x00779526):
    -- then the original counts as used what nobody got.
    commander:SetProductionActive(false)
    local upkeep = {}
    for i = 1, 3 do upkeep[i] = place('uel0105', 10 + 3 * i, -14) end
    for _, unit in upkeep do
        unit:SetConsumptionPerSecondMass(0)
        unit:SetConsumptionPerSecondEnergy(20)
        unit:SetConsumptionActive(true)
    end
    set('ENERGY', 0)
    WaitTicks(5)
    r = read('ENERGY')
    gate.row(r.asked > 1 and r.income < 0.001 and near(r.used, r.asked) and near(r.trend, -r.asked) and
        stat('Economy_Output_Energy') < 0.001, 'upkeep without energy: ' .. say(r) .. ', given ' .. stat('Economy_Output_Energy'))

    -- One of them asks for both, and there is some.
    commander:SetProductionActive(true)
    upkeep[1]:SetConsumptionPerSecondMass(5)
    set('MASS', 500)
    WaitTicks(5)
    r = read('ENERGY')
    local mass = read('MASS')
    local part = stat('Economy_Output_Energy') / r.asked
    gate.row(part > 0.05 and part < 0.95 and near(r.used, r.asked / 3 * part + r.asked * 2 / 3),
        string.format('one in three asks for mass too, and each gets %.3f of it: ', part) .. say(r))
    gate.row(near(mass.used, mass.asked * part) and near(mass.trend, mass.income - mass.used), 'of the mass as well: ' .. say(mass))
    gate.done()
end)
