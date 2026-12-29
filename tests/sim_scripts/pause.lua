-- Pausing a unit tells its script, and a paused job goes on afterwards. The scripts own what a
-- pause costs: OnPaused turns the job's consumption off, OnUnpaused turns it on again. A paused
-- extractor keeps its income.
gate.want = 10
gate.ticks = 6000
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local sx, sz = brain:GetArmyStartPos()

    local function watch(unit)
        local seen = {}
        for _, name in { 'OnPaused', 'OnUnpaused' } do
            local key, shipped = name, unit[name]
            seen[key] = 0
            unit[key] = function(self)
                seen[key] = seen[key] + 1
                return shipped(self)
            end
        end
        return seen
    end
    -- Pause the job of `unit` on `job()` for 40 ticks, then let it go on.
    local function pause_and_resume(unit, what, job)
        local seen = watch(unit)
        local before = job():GetFractionComplete()
        unit:SetPaused(true)
        unit:SetPaused(true)
        WaitTicks(2)
        local held = job():GetFractionComplete()
        local drain = unit:GetConsumptionPerSecondMass()
        WaitTicks(41)
        gate.row(seen.OnPaused == 1 and unit:IsPaused() and before > 0 and before < 1
            and job():GetFractionComplete() == held and drain == 0,
            what .. ' paused at ' .. held .. ': OnPaused ran ' .. seen.OnPaused
            .. ' times, draws ' .. drain .. ', now at ' .. job():GetFractionComplete())
        unit:SetPaused(false)
        WaitTicks(41)
        gate.row(seen.OnUnpaused == 1 and not unit:IsPaused()
            and job():GetFractionComplete() > held,
            what .. ' resumed: OnUnpaused ran ' .. seen.OnUnpaused .. ' times, '
            .. held .. ' -> ' .. job():GetFractionComplete())
    end

    -- An engineer's build. The order is given again, not repeated: it must be
    -- the paused one that finishes.
    local spot
    for d = 20, 60, 4 do
        if brain:CanBuildStructureAt('ueb1201', { sx + d, 0, sz + 30 }) then spot = { sx + d, sz + 30 } break end
    end
    local engineer = place('uel0208', spot[1] - 6, spot[2])
    WaitTicks(3)
    IssueBuildMobile({ engineer }, { spot[1], GetSurfaceHeight(spot[1], spot[2]), spot[2] }, 'ueb1201', {})
    for _ = 1, 300 do
        if engineer.UnitBeingBuilt and engineer.UnitBeingBuilt:GetFractionComplete() > 0.05 then break end
        WaitTicks(1)
    end
    local building = engineer.UnitBeingBuilt
    pause_and_resume(engineer, 'an engineer', function() return building end)
    engineer:SetBuildRate(1000)
    for _ = 1, 300 do
        if building:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    gate.row(building:GetFractionComplete() == 1, 'and finished what it was building')

    -- An extractor that upgrades keeps its own income through the pause.
    local extractor = place('ueb1103', spot[1] + 20, spot[2])
    WaitTicks(30)
    local own = extractor:GetProductionPerSecondMass()
    IssueUpgrade({ extractor }, 'ueb1202')
    for _ = 1, 100 do
        if extractor.UnitBeingBuilt and extractor.UnitBeingBuilt:GetFractionComplete() > 0.01 then break end
        WaitTicks(1)
    end
    local upgrade = extractor.UnitBeingBuilt
    WaitTicks(5)
    local income = brain:GetEconomyIncome('MASS')
    local dip = 0
    ForkThread(function()
        for _ = 1, 80 do
            WaitTicks(1)
            if brain:GetEconomyIncome('MASS') < income - 0.001 then dip = dip + 1 end
        end
    end)
    pause_and_resume(extractor, 'an extractor upgrade', function() return upgrade end)
    -- Vanilla's looks every fifth of a second what it is given, and makes nothing until it
    -- looks again if that is on the beat on which it has just asked (WatchUpgradeConsumption).
    gate.row(own > 0 and extractor:GetProductionPerSecondMass() == own and dip <= 3,
        'the extractor went on making ' .. own .. ' a second, but for ' .. dip .. ' ticks')

    local tank = place('uel0201', sx, sz + 40)
    local caps = tank:GetBlueprint().General.CommandCaps
    local pausable = caps.RULEUCC_Pause or (tank:GetBlueprint().General.ToggleCaps or {}).RULEUTC_GenericToggle
    tank:SetPaused(true)
    gate.row(tank:IsPaused() == (pausable and true or false), 'a unit without the pause cap cannot be paused')
    engineer:SetPaused(true)
    gate.row(engineer:IsPaused(), 'an idle engineer can')

    -- It is the work that waits. Paused, it goes where it is told, and to the site of what
    -- it is to build, and begins when it may.
    local walker = place('uel0208', sx + 14, sz + 30)
    WaitTicks(5)
    walker:SetPaused(true)
    local function far(x, z)
        local at = walker:GetPosition()
        return VDist2(at[1], at[3], x, z)
    end
    local x, z = sx + 14, sz + 50
    IssueMove({ walker }, { x, GetSurfaceHeight(x, z), z })
    for _ = 1, 400 do
        if table.getn(walker:GetCommandQueue()) == 0 then break end
        WaitTicks(1)
    end
    gate.row(walker:IsPaused() and far(x, z) < 1.5, 'paused, it went where it was told, to within ' .. far(x, z))
    local site
    for d = 14, 40, 2 do
        if not site and brain:CanBuildStructureAt('ueb1101', { x + d + 1, 0, z + 1 }) then site = { x + d + 1, z + 1 } end
    end
    local before = far(site[1], site[2])
    IssueBuildMobile({ walker }, { site[1], GetSurfaceHeight(site[1], site[2]), site[2] }, 'ueb1101', {})
    WaitTicks(400)
    local near, none = far(site[1], site[2]), not walker.UnitBeingBuilt
    walker:SetPaused(false)
    WaitTicks(20)
    gate.row(before > 13 and near < 8 and none and walker.UnitBeingBuilt, 'from ' .. before .. ' it walked up to its site, to '
        .. near .. ', waited there, and began when it was let go on')
    gate.done()
end)
