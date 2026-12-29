-- A reclaim ends with the order it belongs to. An engineer that is sent somewhere else must
-- stop earning, stop being 'Reclaiming' (which is also what draws its beam) and leave the wreck
-- alone. The same for one that assists.
gate.want = 7
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local sx, sz = brain:GetArmyStartPos()
    local blueprint
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            blueprint = prop:GetBlueprint().BlueprintId
            break
        end
    end
    -- Far too much to finish while this runs.
    local rock = CreatePropHPR(blueprint, sx + 30, GetSurfaceHeight(sx + 30, sz), sz, 0, 0, 0)
    rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 50000, 0, 10 -- FAF's names
    rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 50000, 0, 10 -- and vanilla's
    local function income() return brain:GetEconomyIncome('MASS') end
    local function near(a, b) return math.abs(a - b) < 0.001 end
    local far = { sx + 60, GetSurfaceHeight(sx + 60, sz), sz }

    local worker = place('uel0105', sx + 28, sz)
    local helper = place('uel0105', sx + 32, sz)
    WaitTicks(20)
    local before = income()
    IssueReclaim({ worker }, rock)
    IssueGuard({ helper }, worker)
    WaitTicks(20)
    gate.row(worker:IsUnitState('Reclaiming') and helper:IsUnitState('Reclaiming')
        and income() > before + 0.001,
        'both reclaim, mass income ' .. before .. ' -> ' .. income())

    IssueClearCommands({ helper })
    IssueMove({ helper }, far)
    WaitTicks(3)
    gate.row(not helper:IsUnitState('Reclaiming'), 'the assistant stopped when it was sent away')
    gate.row(worker:IsUnitState('Reclaiming'), 'the first engineer goes on')

    for _, order in { 'Move', 'Stop' } do
        IssueClearCommands({ worker })
        IssueReclaim({ worker }, rock)
        WaitTicks(60)
        local ran = worker:IsUnitState('Reclaiming')
        IssueClearCommands({ worker })
        if order == 'Move' then IssueMove({ worker }, far) else IssueStop({ worker }) end
        WaitTicks(4)
        local left = rock:GetFractionComplete()
        local after = income()
        WaitTicks(20)
        gate.row(ran and not worker:IsUnitState('Reclaiming') and near(after, before),
            order .. ' ended it (ran=' .. tostring(ran) .. '): mass income ' .. after .. ', before the reclaim ' .. before)
        gate.row(rock:GetFractionComplete() == left and near(income(), before),
            order .. ': the rock keeps what is left of it, income stays ' .. income())
    end
    gate.done()
end)
