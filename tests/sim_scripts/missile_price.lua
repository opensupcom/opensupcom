-- What a silo builds by itself is paid for by its army (exe 0x005d5cb0): it asks for one
-- block after the other, 10 * BuildTime / BuildRate of them, each at its part of the price.
-- The request outlives the missile and is granted one block more, which nobody uses, so a
-- missile costs its price and one block (0x005d5e8c is the only place that replaces it; the
-- same in FAF's exe, 0x005cf3bc).
gate.want = 16
gate.ticks = 9000

ForkThread(function()
    WaitTicks(60)
    local brain = ArmyBrains[1]
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    commander:SetProductionActive(false)
    brain:GiveStorage('ENERGY', 1e6)
    local at = commander:GetPosition()
    local x, z = math.floor(at[1]) + 20.5, math.floor(at[3]) + 20.5
    local FULL = { MASS = 600, ENERGY = 1e6 }

    -- What is taken from the army, with its store filled up again on every tick.
    local taken, filling = nil, true
    ForkThread(function()
        while true do
            if filling then
                for name, full in FULL do
                    local have = brain:GetEconomyStored(name)
                    if taken then taken[name] = taken[name] + full - have end
                    if have > full then brain:TakeResource(name, have - full) else brain:GiveResource(name, full - have) end
                end
            end
            WaitTicks(1)
        end
    end)

    -- A silo that builds `faster` times as fast as its blueprint says, and its missile.
    local function silo(id, faster)
        local s = { unit = CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0) }
        s.unit:SetAutoMode(false)
        WaitTicks(5)
        for i = 1, s.unit:GetWeaponCount() do
            local w = s.unit:GetWeapon(i):GetBlueprint()
            if w.CountedProjectile and not s.missile then
                s.missile, s.nuke = __blueprints[string.lower(w.ProjectileId)].Economy, w.NukeWeapon
            end
        end
        s.unit:SetConsumptionActive(false)
        s.unit:SetProductionActive(false)
        s.unit:SetBuildRate(s.unit:GetBuildRate() * faster)
        s.blocks = 10 * s.missile.BuildTime / s.unit:GetBuildRate()
        s.mass, s.energy = s.missile.BuildCostMass / s.blocks, s.missile.BuildCostEnergy / s.blocks
        s.has = function() if s.nuke then return s.unit:GetNukeSiloAmmoCount() end return s.unit:GetTacticalSiloAmmoCount() end
        s.order = function() if s.nuke then IssueSiloBuildNuke({ s.unit }) else IssueSiloBuildTactical({ s.unit }) end end
        -- Ticks until it has one more.
        s.wait = function(most)
            local had, ticks = s.has(), 0
            while s.has() == had and ticks < most do WaitTicks(1) ticks = ticks + 1 end
            return ticks
        end
        return s
    end
    local function away(s) s.unit:Destroy() WaitTicks(5) end
    local function near(a, b, by) return math.abs(a - b) <= by end
    local function start() WaitTicks(2) taken = { MASS = 0, ENERGY = 0 } end

    for _, id in { 'ueb2305', 'ueb4302', 'ueb2108', 'ues0304', 'xss0302' } do
        local s = silo(id, 10)
        start()
        s.order()
        local ticks = s.wait(1000)
        WaitTicks(10)
        gate.row(s.has() == 1 and near(taken.MASS, s.missile.BuildCostMass + s.mass, 0.5)
                     and near(taken.ENERGY, s.missile.BuildCostEnergy + s.energy, 50) and near(ticks, s.blocks + 3, 2),
                 id .. ': price ' .. s.missile.BuildCostMass .. ' / ' .. s.missile.BuildCostEnergy .. ', a block ' .. s.mass .. ' / ' .. s.energy
                     .. ', paid ' .. taken.MASS .. ' / ' .. taken.ENERGY .. ' in ' .. ticks .. ' ticks')
        away(s)
    end

    -- The numbers of the panels, and a pause: at most the block that has been asked for.
    local s = silo('ueb2108', 5)
    s.order()
    WaitTicks(12)
    local shown = gate.shown(s.unit):GetEconData()
    gate.row(near(shown.massRequested, s.mass * 10, 0.01) and near(shown.energyRequested, s.energy * 10, 0.01)
                 and near(shown.massConsumed, s.mass * 10, 0.01) and near(brain:GetEconomyRequested('MASS'), s.mass, 0.01),
             'at work it asks for ' .. shown.massRequested .. ' mass and ' .. shown.energyRequested .. ' energy a second, and takes '
                 .. shown.massConsumed .. '; its army is asked for ' .. brain:GetEconomyRequested('MASS') .. ' a tick')
    s.unit:SetPaused(true)
    WaitTicks(3)
    start()
    local done = s.unit:GetWorkProgress()
    WaitTicks(30)
    gate.row(done > 0 and s.unit:GetWorkProgress() == done and taken.MASS < 0.01, 'a pause holds it at ' .. done .. ' and costs ' .. taken.MASS)
    s.unit:SetPaused(false)
    gate.row(s.wait(200) < 200, 'and it goes on')
    -- A stop.
    s.order()
    WaitTicks(12)
    s.unit:StopSiloBuild()
    WaitTicks(3)
    start()
    WaitTicks(30)
    shown = gate.shown(s.unit):GetEconData()
    gate.row(taken.MASS < 0.01 and shown.massRequested < 0.01 and s.unit:GetWorkProgress() == 0,
             'stopped it costs ' .. taken.MASS .. ' and asks for ' .. shown.massRequested)

    -- Half of what it asks for: twice the time.
    local function timed(part)
        WaitTicks(3)
        filling = false
        brain:TakeResource('MASS', 1e9)
        commander:SetProductionPerSecondMass(s.mass * 10 * part)
        commander:SetProductionPerSecondEnergy(s.energy * 10 * 2)
        commander:SetProductionActive(true)
        s.order()
        WaitTicks(2)
        brain:TakeResource('MASS', 1e9)
        local ticks = s.wait(1000)
        commander:SetProductionActive(false)
        filling = true
        return ticks
    end
    local all, half = timed(1.001), timed(0.5005)
    gate.row(near(half - 1, 2 * (all - 1), 4), 'with all it asks for ' .. all .. ' ticks, with half of the mass ' .. half)
    away(s)

    -- What the neighbours save.
    s = silo('ueb2108', 10)
    s.unit.EnergyBuildAdjMod, s.unit.MassBuildAdjMod = 0.75, 0.5
    start()
    s.order()
    s.wait(200)
    WaitTicks(10)
    local part = 1 + 1 / s.blocks
    gate.row(near(taken.MASS, s.missile.BuildCostMass * 0.5 * part, 0.5) and near(taken.ENERGY, s.missile.BuildCostEnergy * 0.75 * part, 5),
             'with neighbours that save a half and a quarter: ' .. taken.MASS .. ' / ' .. taken.ENERGY)
    away(s)

    -- Somebody who helps pays for the part that is his.
    s = silo('ueb2305', 5)
    s.order()
    local alone = s.wait(1000)
    local helper = CreateUnitHPR('uel0309', 'ARMY_1', x + 9, GetSurfaceHeight(x + 9, z), z, 0, 0, 0)
    WaitTicks(5)
    helper:SetProductionActive(false)
    helper:SetBuildRate(s.unit:GetBuildRate())
    IssueGuard({ helper }, s.unit)
    WaitTicks(20)
    start()
    s.order()
    local helped = s.wait(1000)
    IssueClearCommands({ helper })
    WaitTicks(10)
    gate.row(helped < 0.6 * alone and helped > 0.45 * alone and taken.MASS >= s.missile.BuildCostMass and taken.MASS < s.missile.BuildCostMass * 1.03,
             'alone ' .. alone .. ' ticks, with a helper as fast ' .. helped .. ', and it costs ' .. taken.MASS)
    helper:Destroy()

    -- Given away with half a missile it costs the giver nothing more. In FAF the half goes
    -- along (SimUtils, GiveNukeSiloBlocks); in vanilla the other begins anew.
    s.order()
    WaitTicks(math.floor(s.blocks / 2))
    done = s.unit:GetWorkProgress()
    import('/lua/SimUtils.lua').TransferUnitsOwnership({ s.unit }, 2)
    WaitTicks(5)
    start()
    local new = ArmyBrains[2]:GetListOfUnits(categories.ueb2305, false)[1]
    local kept = new and new:GetWorkProgress()
    WaitTicks(20)
    gate.row(new and taken.MASS < 0.01 and done > 0.4 and near(kept, new.Blueprint and done or 0, 0.02),
             'given away at ' .. done .. ' it costs the giver ' .. taken.MASS .. ' and is at ' .. tostring(kept))
    if new then new:Destroy() end

    -- FAF gives a silo the blocks that somebody else has made, and the rest is to be paid.
    s = silo('ueb2305', 10)
    local faf = s.unit.Blueprint ~= nil
    if faf then moho.unit_methods.GiveNukeSiloAmmo(s.unit, 200, true) end
    start()
    s.order()
    s.wait(1000)
    WaitTicks(10)
    local left = faf and s.blocks - 200 or s.blocks
    gate.row(near(taken.MASS, (left + 1) * s.mass, 0.5), 'with ' .. (s.blocks - left) .. ' blocks to begin with it costs ' .. taken.MASS)
    away(s)

    -- A stop tells no script (exe 0x005d5c00), so the Yolona Oss does not show a missile that
    -- is not there: its OnSiloBuildEnd sets MissileBuilt.
    s = silo('xsb2401', 10)
    s.order()
    WaitTicks(20)
    local begun = s.unit.MissileBuilt == false and s.unit:IsUnitState('SiloBuildingAmmo')
    s.unit:StopSiloBuild()
    WaitTicks(10)
    gate.row(begun and not s.unit.MissileBuilt and not s.unit:IsUnitState('SiloBuildingAmmo') and s.has() == 0,
             'a Yolona Oss stopped at its work has a missile to show: ' .. tostring(s.unit.MissileBuilt))
    away(s)

    -- And one that is killed costs nothing more.
    s = silo('ueb2305', 5)
    s.order()
    WaitTicks(50)
    s.unit:Kill()
    WaitTicks(2)
    start()
    WaitTicks(20)
    gate.row(taken.MASS < 0.01, 'killed at its work it costs ' .. taken.MASS)
    gate.done()
end)
