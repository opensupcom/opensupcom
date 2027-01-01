-- A reclaim ends with the order it belongs to. An engineer that is sent somewhere else must
-- stop earning, stop being 'Reclaiming' (which is also what draws its beam) and leave the wreck
-- alone. The same for one that assists.
gate.want = 11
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

    -- When the scripts hear of the end, the order is still in the list (exe 0x006f4d74, 0x004092d5).
    -- What they order from inside goes with the rest, if the list is being cleared (0x006f4d94).
    rock:Destroy()
    local stops, starts, answers = {}, {}, false
    local function hook(name, list)
        local shipped = worker[name]
        worker[name] = function(self, a, b)
            table.insert(list, { tick = GetGameTick(), orders = table.getn(self:GetCommandQueue()) })
            if answers then IssueMove({ self }, far) end
            return shipped(self, a, b)
        end
    end
    hook('OnStopReclaim', stops)
    hook('OnStartReclaim', starts)
    IssueClearCommands({ worker })
    IssueMove({ worker }, { sx + 28, GetSurfaceHeight(sx + 28, sz), sz })
    WaitTicks(150)
    local stones = {}
    for i = 1, 3 do
        local at = sz - 2 + i
        stones[i] = CreatePropHPR(blueprint, sx + 30, GetSurfaceHeight(sx + 30, at), at, 0, 0, 0)
        stones[i].MaxMassReclaim, stones[i].MaxEnergyReclaim, stones[i].TimeReclaim = 5, 0, i == 3 and 1000 or 1
        stones[i].MassReclaim, stones[i].EnergyReclaim, stones[i].ReclaimTimeMassMult = 5, 0, i == 3 and 1000 or 1
        IssueReclaim({ worker }, stones[i])
    end
    for _ = 1, 600 do
        if starts[3] then break end
        WaitTicks(1)
    end
    local function said(list, what)
        local text = ''
        for _, one in list do text = text .. ' ' .. one[what] end
        return text
    end
    gate.row(stops[2] and stops[1].orders == 3 and stops[2].orders == 2,
        'used up: it hears while the order is still there, orders' .. said(stops, 'orders'))
    gate.row(starts[3] and starts[2].tick == stops[1].tick and starts[3].tick == stops[2].tick,
        'the next one begins in the same tick: ends' .. said(stops, 'tick') .. ', begins' .. said(starts, 'tick'))
    answers = true
    IssueClearCommands({ worker })
    gate.row(stops[3] and stops[3].orders == 1, 'cleared: it hears at once, orders' .. said(stops, 'orders'))
    gate.row(table.getn(worker:GetCommandQueue()) == 0,
        'and what it orders then is cleared too: ' .. table.getn(worker:GetCommandQueue()) .. ' left')
    gate.done()
end)
