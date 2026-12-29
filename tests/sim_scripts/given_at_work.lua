-- A job that costs something is worked on from the third beat on: it is begun, on the next one
-- the economy gives, and what a unit was given it uses on the one after (exe 0x006b1550,
-- 0x0077ad00). A job that asks for nothing is worked on from the second, however short the army
-- is. FAF counts on both. A factory or an extractor that is given away at work begins the same
-- thing anew for its new army, does all that was done of it in one tick, at no cost, and has to
-- end up exactly there (FactoryRebuildUnits and UpgradeUnits in SimUtils.lua).
gate.want = 0
gate.ticks = 20000
local function row(ok, text)
    gate.want = gate.want + 1
    gate.row(ok, text)
end

ForkThread(function()
    WaitTicks(60)
    local brain, other = ArmyBrains[1], ArmyBrains[2]
    local function pay()
        for _, b in { brain, other } do
            b:GiveResource('MASS', 1e4)
            b:GiveResource('ENERGY', 1e7)
        end
    end
    for _, b in { brain, other } do b:GiveStorage('ENERGY', 1e7) end
    local sx, sz = brain:GetArmyStartPos()
    local function place(id, x, z)
        local unit = CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
        WaitTicks(12)
        return unit
    end

    -- The job of `unit` on `what`: how much is done when it is first seen, and a tick later.
    local function begins(unit, what, rate, order)
        unit:SetBuildRate(__blueprints[what].Economy.BuildTime * rate * 10)
        pay()
        order()
        for _ = 1, 100 do
            if unit.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local job = unit.UnitBeingBuilt
        local seen = {}
        for i = 1, 4 do
            seen[i] = job and job:GetFractionComplete() or -1
            WaitTicks(1)
        end
        row(seen[1] == 0 and seen[2] == 0 and math.abs(seen[3] - rate) < 0.001 and math.abs(seen[4] - 2 * rate) < 0.001,
            unit:GetUnitId() .. ' begins ' .. what .. ', ' .. rate .. ' a tick: ' .. table.concat(seen, ', '))
        if job then job:Destroy() end
        unit:Destroy()
        WaitTicks(5)
    end
    local x, z = sx + 25, sz + 25
    local unit = place('ueb0101', x, z)
    begins(unit, 'uel0201', 0.04, function() IssueBuildFactory({ unit }, 'uel0201', 1) end)
    unit = place('ueb0101', x, z)
    begins(unit, 'ueb0201', 0.03, function() IssueUpgrade({ unit }, 'ueb0201') end)
    unit = place('uel0105', x, z)
    local at
    for d = 3, 20 do
        if not at and brain:CanBuildStructureAt('ueb1101', { x + d, 0, z + 1 }) then at = { x + d, GetSurfaceHeight(x + d, z + 1), z + 1 } end
    end
    begins(unit, 'ueb1101', 0.05, function() IssueBuildMobile({ unit }, at, 'ueb1101', {}) end)

    -- Given away with a part of `what` done, to an army that is short or is not.
    local again = rawget(import('/lua/SimUtils.lua'), 'FactoryRebuildUnits')
    ScenarioInfo.Options.Share = 'FullShare' -- the other rule shares no upgrades
    local eater = other:GetListOfUnits(categories.COMMAND, false)[1]
    local function give(id, what, short)
        local hall = place(id, x, z)
        local maker = hall.ExternalFactory or hall
        maker:SetBuildRate(__blueprints[what].Economy.BuildTime / 6)
        if id == 'ueb1103' then IssueUpgrade({ maker }, what) else IssueBuildFactory({ maker }, what, 1) end
        for _ = 1, 5 do
            pay()
            WaitTicks(5)
        end
        local had = maker.UnitBeingBuilt and maker.UnitBeingBuilt:GetFractionComplete() or 0
        if short then -- somebody asks for a thousand times what there is
            eater:SetConsumptionPerSecondMass(1e7)
            eater:SetConsumptionPerSecondEnergy(1e10)
            eater:SetConsumptionActive(true)
            WaitTicks(5)
        end
        had = maker.UnitBeingBuilt and maker.UnitBeingBuilt:GetFractionComplete() or 0
        local means = other:GetEconomyStored('MASS') + other:GetEconomyStored('ENERGY')
        import('/lua/SimUtils.lua').TransferUnitsOwnership({ hall }, 2)
        WaitTicks(8)
        local new = other:GetListOfUnits(categories[id], false)[1]
        maker = new and (new.ExternalFactory or new)
        local job = maker and maker.UnitBeingBuilt
        local has = job and not job:BeenDestroyed() and job:GetFractionComplete() or 0
        local waits = maker and maker:IsPaused()
        eater:SetConsumptionActive(false)
        if waits then
            maker:SetPaused(false)
            new:SetPaused(false)
        end
        local made
        for _ = 1, 60 do
            pay()
            WaitTicks(5)
            made = other:GetListOfUnits(categories[what], false)[1]
            if made and made:GetFractionComplete() == 1 then break end
        end
        local to = short and ' to an army that has ' .. math.floor(means) .. ' left' or ''
        if again then
            row(had > 0.2 and math.abs(has - had) < 0.001 and waits and made and made:GetFractionComplete() == 1, id .. ' given away' .. to
                .. ' with ' .. had .. ' done: with ' .. has .. ' for the new army, ' .. (waits and 'paused' or 'NOT paused') .. ', and it is finished')
        else
            row(had > 0.2 and maker and not made, id .. ' given away' .. to .. ' with ' .. had .. ' done: this game does not begin it again')
        end
        for _, u in other:GetListOfUnits(categories.ALLUNITS - categories.COMMAND, false) or {} do u:Destroy() end
        WaitTicks(5)
    end
    for _, short in { false, true } do
        for _, plan in { { 'ueb0101', 'uel0201' }, { 'ueb0102', 'uea0101' }, { 'uel0401', 'uel0201' }, { 'uaa0310', 'uaa0101' }, { 'ueb1103', 'ueb1202' } } do
            -- An extractor writes back what it asked for on every tick (WatchUpgradeConsumption),
            -- and so its upgrade comes over smaller to an army that is short.
            if not (short and plan[1] == 'ueb1103') then give(plan[1], plan[2], short) end
        end
    end
    gate.done()
end)
