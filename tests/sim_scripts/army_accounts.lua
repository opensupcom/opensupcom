-- The accounts of an army, from which the scores are worked out. The engine writes every stat
-- that a script of the game asks for by name. What came in has been spent, given away or lost,
-- or is there. What one army lost another destroyed, if it holds it for an enemy, at the price
-- of what was built of it (exe 0x006aeeca to 0x006af1d8), and who was not killed is nobody's
-- loss.
gate.want = 26
gate.ticks = 6000

local ME, FOE = 1, 2
local NEVER = -12345

ForkThread(function()
    WaitTicks(1)
    local mine, theirs = ArmyBrains[ME], ArmyBrains[FOE]
    local function stat(brain, name) return brain:GetArmyStat(name, NEVER).Value end
    local function had(brain, name) return brain:GetArmyStat(name, 0).Value end
    local function near(a, b) return math.abs(a - b) <= 0.01 + math.abs(b) * 0.0001 end
    local x, z = mine:GetArmyStartPos()
    local function place(id, army, dx, dz)
        local u = CreateUnitHPR(id, 'ARMY_' .. army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        if EntityCategoryContains(categories.MOBILE, u) then u:SetFireState(1) end
        return u
    end
    local function score(brain)
        if brain.CalculateScore then return brain:CalculateScore() end
        return import('/lua/sim/score.lua').CalculateBrainScore(brain)
    end
    -- What there is, of what came in and what went out. The scripts of a commander give
    -- an army what it begins with, and that came in like the rest.
    local function balanced(brain, kind)
        local came = had(brain, 'Economy_TotalProduced_' .. kind)
        local went = had(brain, 'Economy_TotalConsumed_' .. kind) + had(brain, 'Economy_AccumExcess_' .. kind) +
            had(brain, 'Economy_Shared_' .. kind)
        local there = brain:GetEconomyStored(string.upper(kind))
        return came > 0 and near(came - went, there),
            string.format('%.2f %s came, %.2f went, %.2f is there', came, kind, went, there)
    end
    WaitTicks(30)
    for _, kind in { 'Mass', 'Energy' } do
        local ok, text = balanced(mine, kind)
        gate.row(ok, 'at the beginning ' .. text)
    end

    -- Given by a script: it came in, on the army's next turn.
    local before, there = had(mine, 'Economy_TotalProduced_Mass'), mine:GetEconomyStored('MASS')
    WaitTicks(1)
    local alone = had(mine, 'Economy_TotalProduced_Mass') - before
    before = had(mine, 'Economy_TotalProduced_Mass')
    mine:GiveResource('Mass', 777)
    WaitTicks(1)
    gate.row(near(had(mine, 'Economy_TotalProduced_Mass') - before, alone + 777), 'what a script gives came in')

    -- A fight. What the dead one was worth goes from one account to the other.
    local names = { 'Units_Killed', 'Units_MassValue_Lost', 'Units_EnergyValue_Lost', 'Enemies_Killed',
        'Enemies_MassValue_Destroyed', 'Enemies_EnergyValue_Destroyed', 'Enemies_Commanders_Destroyed' }
    local function all()
        local t = {}
        for _, army in { ME, FOE } do
            t[army] = {}
            for i, name in names do t[army][i] = had(ArmyBrains[army], name) end
        end
        return t
    end
    local function change(act)
        local old = all()
        act()
        WaitTicks(1)
        local new = all()
        for army, row in new do
            for i, v in row do row[i] = v - old[army][i] end
        end
        return new
    end
    local function is(row, want)
        for i, v in want do
            if not near(row[i], v) then return false end
        end
        return true
    end
    local function say(t) return table.concat(t[FOE], ' ') .. ' and ' .. table.concat(t[ME], ' ') end
    local nothing = { 0, 0, 0, 0, 0, 0, 0 }
    local hunter = place('uel0201', ME, -20, 0)
    hunter:SetCanTakeDamage(false)
    local victim = place('ual0201', FOE, 20, 0)
    WaitTicks(5)
    local price = victim:GetBlueprint().Economy
    local mass, energy = price.BuildCostMass, price.BuildCostEnergy
    local points = score(mine)
    local got = change(function() victim:Kill(hunter, 'Normal', 0) end)
    gate.row(mass > 0 and is(got[FOE], { 1, mass, energy, 0, 0, 0, 0 }), 'the dead one was lost: ' .. say(got))
    gate.row(is(got[ME], { 0, 0, 0, 1, mass, energy, 0 }), 'and an enemy destroyed the same')
    WaitTicks(1)
    gate.row(score(mine) - points >= math.floor((mass + energy / 20) / 2) - 1,
        'the score grows by it: ' .. points .. ' to ' .. score(mine))

    -- One that is not finished yet: as much as was built of it.
    local maker = place('ual0105', FOE, 24, 24)
    WaitTicks(3)
    local bx, bz
    for d = 0, 40, 4 do
        if theirs:CanBuildStructureAt('uab2101', { x + 28 + d, 0, z + 28 }) then bx, bz = x + 28 + d, z + 28 break end
    end
    IssueBuildMobile({ maker }, { bx, GetSurfaceHeight(bx, bz), bz }, 'uab2101', {})
    local half
    for _ = 1, 600 do
        half = maker.UnitBeingBuilt
        if half and half:GetFractionComplete() > 0.3 then break end
        WaitTicks(1)
    end
    local part = 0
    price = half:GetBlueprint().Economy
    got = change(function()
        part = half:GetFractionComplete()
        half:Kill(hunter, 'Normal', 0)
    end)
    gate.row(part > 0.3 and part < 1 and is(got[FOE], { 1, price.BuildCostMass * part, price.BuildCostEnergy * part }) and
        is(got[ME], { 0, 0, 0, 1, price.BuildCostMass * part, price.BuildCostEnergy * part }),
        string.format('of %.3f of a building of %d: ', part, price.BuildCostMass) .. say(got))
    maker:Destroy()

    -- By one of its own side, by an ally, by somebody who is no enemy, by nobody.
    local own = place('ual0201', FOE, 20, 4)
    for _, how in { { 'Enemy', own, 'one of its own' }, { 'Ally', hunter, 'an ally' }, { 'Neutral', hunter, 'a neutral army' },
        { 'Enemy', nil, 'nobody' } } do
        SetAlliance('ARMY_1', 'ARMY_2', how[1])
        local dying = place('ual0201', FOE, 30, 0)
        WaitTicks(3)
        got = change(function() dying:Kill(how[2], 'Normal', 0) end)
        gate.row(is(got[FOE], { 1, mass, energy, 0, 0, 0, 0 }) and is(got[ME], nothing),
            'killed by ' .. how[3] .. ' it is lost, and nobody\'s kill: ' .. say(got))
    end
    own:Destroy()

    -- Who goes without being killed is not lost: destroyed by a script, given away, made
    -- into something better, reclaimed.
    local function kept(act, what)
        local t = change(act)
        gate.row(is(t[FOE], nothing) and is(t[ME], nothing), what .. ' it is not lost: ' .. say(t))
    end
    local gone = place('ual0201', FOE, 34, 0)
    WaitTicks(3)
    kept(function()
        gone:Destroy()
        WaitTicks(2)
    end, 'destroyed by a script')
    local gift = place('ual0201', FOE, 34, 4)
    WaitTicks(3)
    local history = had(mine, 'Units_History')
    kept(function()
        ChangeUnitArmy(gift, ME)
        WaitTicks(2)
    end, 'given away')
    gate.row(had(mine, 'Units_History') == history + 1, 'and whoever got it has had one more')
    local pump
    local built = had(mine, 'Units_MassValue_Built')
    for d = 0, 60, 4 do
        if mine:CanBuildStructureAt('ueb0101', { x + d, 0, z - 40 }) then
            pump = place('ueb0101', ME, d, -40)
            break
        end
    end
    mine:GiveStorage('Energy', 100000)
    kept(function()
        pump:SetBuildRate(1000)
        IssueUpgrade({ pump }, 'ueb0201')
        for _ = 1, 600 do
            mine:GiveResource('Mass', 500)
            mine:GiveResource('Energy', 5000)
            if pump:BeenDestroyed() then break end
            WaitTicks(1)
        end
    end, 'a factory became a better one,')
    gate.row(pump:BeenDestroyed(), 'and it did')
    built = had(mine, 'Units_MassValue_Built') - built
    gate.row(near(built, __blueprints.ueb0201.Economy.BuildCostMass), 'what was built is worth ' .. built
        .. ', without the first one, which a script put there')

    -- Reclaimed: it came in, and is counted by itself as well.
    local engineer = place('uel0105', ME, -10, 10)
    local food = place('ual0201', FOE, -10, 14)
    food:Kill(nil, 'Normal', 0)
    local wreck
    for _ = 1, 200 do
        for _, prop in GetReclaimablesInRect(Rect(x - 14, z + 10, x - 6, z + 18)) or {} do
            if IsProp(prop) and prop:GetBlueprint().BlueprintId ~= nil and
                (prop.AssociatedBP == 'ual0201' or prop.IsWreckage) then wreck = prop end
        end
        if wreck then break end
        WaitTicks(1)
    end
    WaitTicks(5)
    -- What has been shot at is worth less.
    local _, _, worth = wreck:GetReclaimCosts(engineer)
    worth = worth * math.min(wreck:GetFractionComplete(), wreck:GetHealth() / wreck:GetMaxHealth())
    local reclaimed, came = had(mine, 'Economy_Reclaimed_Mass'), had(mine, 'Economy_TotalProduced_Mass')
    local ticks = GetGameTick()
    IssueReclaim({ engineer }, wreck)
    for _ = 1, 600 do
        if wreck:BeenDestroyed() then break end
        WaitTicks(1)
    end
    WaitTicks(3)
    local more = had(mine, 'Economy_Reclaimed_Mass') - reclaimed
    gate.row(worth > 0 and near(more, worth), string.format('a wreck of %.1f gave %.1f', worth, more))
    gate.row(had(mine, 'Economy_TotalProduced_Mass') - came >= more, 'and that is a part of what came in')

    -- A commander.
    local commander = place('ual0001', FOE, 90, 0)
    WaitTicks(5)
    price = commander:GetBlueprint().Economy
    got = change(function() commander:Kill(hunter, 'Normal', 0) end)
    gate.row(is(got[ME], { 0, 0, 0, 1, price.BuildCostMass, price.BuildCostEnergy, 1 }), 'a commander counts as one: ' .. say(got))
    gate.row(had(mine, 'Enemies_Commanders_Destroyed') == 1, 'and nobody before was one')

    for army, brain in { mine, theirs } do
        for _, kind in { 'Mass', 'Energy' } do
            local ok, text = balanced(brain, kind)
            gate.row(ok and had(brain, 'Economy_TotalConsumed_' .. kind) > 0, 'at the end, army ' .. army .. ': ' .. text)
        end
    end

    -- Who asks gets an answer.
    maker = place('uel0105', ME, -24, 24)
    WaitTicks(3)
    for d = 0, 40, 4 do
        if mine:CanBuildStructureAt('ueb2101', { x - 28 - d, 0, z + 28 }) then bx, bz = x - 28 - d, z + 28 break end
    end
    IssueBuildMobile({ maker }, { bx, GetSurfaceHeight(bx, bz), bz }, 'ueb2101', {})
    for _ = 1, 400 do
        if maker.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local asked, silent = 0, ''
    for name, files in gate.stats_asked() do
        asked = asked + 1
        local answered = stat(mine, name) ~= NEVER or stat(theirs, name) ~= NEVER or
            mine:GetBlueprintStat(name, categories.ALLUNITS) > 0
        if not answered then silent = silent .. ' ' .. name end
    end
    gate.row(asked > 25 and silent == '', asked .. ' stats are asked for, of which nobody writes:' .. silent)
    gate.done()
end)
