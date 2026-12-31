-- What lies on a site is reclaimed first, by the builder. Only the wreck of a building of the same
-- kind (Economy.RebuildBonusIds) that lies exactly there stays: the new one begins with the share
-- that the scripts give for what is left of it, and the wreck is gone then.
gate.want = 27
gate.ticks = 12000

local function place(bp, x, z, army)
    return CreateUnitHPR(bp, army or 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

-- A square of open water at least five deep, or of level dry ground, with nothing on it.
local function site(size, water)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 0.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

-- FAF's script counts by the mass that is left in the wreck, vanilla's engine by the part that is
-- left of it.
local function share_of(builder, wreck, bp)
    if builder.SetRebuildProgress then
        local whole = bp.Economy.BuildCostMass * bp.Wreckage.MassMult
        return wreck.ReclaimLeft * wreck.MaxMassReclaim / whole * 0.5
    end
    return builder:GetRebuildBonus(bp) * wreck:GetFractionComplete()
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 1000000)
    brain:GiveStorage('Energy', 10000000)

    local function wreck_of(id, x, z)
        local unit = place(id, x, z, 'ARMY_2')
        WaitTicks(2)
        local wreck = unit:CreateWreckageProp(0)
        unit:Destroy()
        WaitTicks(2)
        return wreck
    end

    -- One engineer puts up `id` in the middle of (x, z), where `props` lie.
    local function build(id, x, z, props)
        local bp = __blueprints[id]
        local engineer = place('uel0105', x - bp.Footprint.SizeX / 2 - 4, z)
        WaitTicks(5)
        local seen = { reclaims = {}, stops = 0, asked = 0 }
        local start, stop, bonus = engineer.OnStartReclaim, engineer.OnStopReclaim, engineer.GetRebuildBonus
        engineer.OnStartReclaim = function(self, target)
            table.insert(seen.reclaims, target)
            return start(self, target)
        end
        engineer.OnStopReclaim = function(self, target)
            seen.stops = seen.stops + 1
            return stop(self, target)
        end
        engineer.GetRebuildBonus = function(self, what)
            seen.asked = seen.asked + 1
            seen.asked_for = what.BlueprintId
            return bonus(self, what)
        end
        IssueBuildMobile({ engineer }, { x, GetSurfaceHeight(x, z), z }, id, {})
        local built
        for _ = 1, 2400 do
            brain:GiveResource('Mass', 1000000)
            brain:GiveResource('Energy', 10000000)
            WaitTicks(1)
            built = engineer.UnitBeingBuilt
            if built then break end
        end
        seen.built = built
        if not built then engineer:Destroy() return seen end
        seen.left = 0
        for _, prop in props do if not prop:BeenDestroyed() then seen.left = seen.left + 1 end end
        for _ = 1, 40 do -- FAF's share is in its health, and counts with the first work that is done
            if built:GetFractionComplete() > 0 then break end
            WaitTicks(1)
        end
        seen.first, seen.health = built:GetFractionComplete(), built:GetHealth() / built:GetMaxHealth()
        WaitTicks(10)
        seen.tick = (built:GetFractionComplete() - seen.first) / 10
        seen.y = built:GetPosition()[2]
        built:Destroy()
        engineer:Destroy()
        WaitTicks(2)
        return seen
    end
    local function about(a, b, by) return math.abs(a - b) <= by end
    local function named(seen, prop)
        for _, one in seen.reclaims do if one == prop then return true end end
        return false
    end

    for _, where in { 'land', 'water' } do
        local x, z = site(60, where == 'water')
        x, z = x + 30, z + 30
        local own, other = 'ueb0101', 'xsb0101'
        if where == 'water' then own, other = 'ueb0103', 'xsb0203' end
        local bp = __blueprints[own]

        local plain = build(own, x, z, {})
        gate.row(plain.built and plain.asked == 0 and plain.first < 6 * plain.tick and plain.tick > 0,
            where .. ': ' .. own .. ' on empty ground begins from nothing: ' .. tostring(plain.first))
        local level = where == 'water' and GetSurfaceHeight(x, z) or GetTerrainHeight(x, z)
        gate.row(about(plain.y, level, 0.1), where .. ': it stands at ' .. plain.y .. ', ' .. level .. ' expected')

        -- The same kind.
        local wreck = wreck_of(own, x, z)
        local judge = place('uel0105', x + 20, z)
        local share = share_of(judge, wreck, bp)
        local seen = build(own, x, z, { wreck })
        gate.row(share > 0 and seen.asked == 1 and seen.asked_for == bp.BlueprintId,
            where .. ': the script is asked once for the bonus on a wreck of ' .. own .. ': ' .. seen.asked .. ', ' .. share)
        gate.row(seen.built and about(seen.first, share, 6 * plain.tick) and seen.first >= share,
            where .. ': it begins with ' .. tostring(seen.first) .. ', the wreck was good for ' .. share)
        gate.row(seen.built and about(seen.health, share, 0.02 + 6 * plain.tick),
            where .. ': and with that part of its health: ' .. tostring(seen.health))
        gate.row(table.getn(seen.reclaims) == 0 and seen.left == 0, where .. ': the wreck is gone and nobody reclaimed it')

        -- Half of it is left.
        wreck = wreck_of(own, x, z)
        IssueReclaim({ judge }, wreck)
        for _ = 1, 3000 do
            WaitTicks(1)
            if wreck:BeenDestroyed() or wreck:GetFractionComplete() < 0.6 then break end
        end
        IssueClearCommands({ judge })
        WaitTicks(2)
        local half = share_of(judge, wreck, bp)
        seen = build(own, x, z, { wreck })
        gate.row(half < 0.7 * share and seen.built and about(seen.first, half, 6 * plain.tick) and seen.first >= half,
            where .. ': of a wreck that is partly reclaimed ' .. half .. ' is given, and it begins with ' .. tostring(seen.first))

        -- Another kind, and the same a little aside.
        wreck = wreck_of(other, x, z)
        seen = build(own, x, z, { wreck })
        gate.row(seen.built and named(seen, wreck) and seen.stops == 1 and seen.left == 0 and seen.asked == 0,
            where .. ': a wreck of ' .. other .. ' is reclaimed first, by the builder: ' .. table.getn(seen.reclaims))
        gate.row(seen.built and seen.first < 6 * plain.tick, where .. ': and the building begins from nothing: ' .. tostring(seen.first))
        wreck = wreck_of(own, x + 2, z)
        seen = build(own, x, z, { wreck })
        gate.row(seen.built and named(seen, wreck) and seen.left == 0 and seen.asked == 0 and seen.first < 6 * plain.tick,
            where .. ': so is a wreck of ' .. own .. ' that lies two ogrids aside')
        wreck = wreck_of(own, x + bp.Footprint.SizeX + 2, z)
        seen = build(own, x, z, { wreck })
        gate.row(seen.built and table.getn(seen.reclaims) == 0 and seen.left == 1, where .. ': one beside the site stays')
        if not wreck:BeenDestroyed() then wreck:Destroy() end
        judge:Destroy()
    end

    -- Trees: each is reclaimed in vanilla; FAF's script does away with single ones.
    local x, z = site(60, false)
    x, z = x + 30, z + 30
    local tree
    for id, bp in __blueprints do
        if bp.ScriptModule == '/lua/proptree.lua' and bp.ScriptClass == 'Tree' and string.find(id, '/trees/')
            and not (tree and tree < id) then
            tree = id
        end
    end
    local obstructs = false
    for _, name in __blueprints[tree].Categories do obstructs = obstructs or name == 'OBSTRUCTSBUILDING' end
    local bystander = place('uel0105', x + 24, z)
    local vanilla = not bystander.SetRebuildProgress
    local wood = {}
    for _, dx in { -1.3, 0.2, 1.4 } do
        table.insert(wood, CreatePropHPR(tree, x + dx, GetSurfaceHeight(x + dx, z), z, 0, 0, 0))
    end
    local far = CreatePropHPR(tree, x + 16, GetSurfaceHeight(x + 16, z), z, 0, 0, 0)
    WaitTicks(2)
    local seen = build('ueb0101', x, z, wood)
    local wanted = (vanilla or obstructs) and 3 or 0
    gate.row(seen.built and table.getn(seen.reclaims) == wanted,
        table.getn(seen.reclaims) .. ' of 3 trees on the site are reclaimed, ' .. wanted .. ' expected')
    gate.row(seen.built and seen.left == 0, 'none of them stands when the building is begun: ' .. tostring(seen.left))
    gate.row(not far:BeenDestroyed() and far:GetFractionComplete() == 1, 'one beside the site stands')

    -- A wreck and a tree: the nearest goes first, and the wreck counts all the same.
    local wreck = wreck_of('ueb0101', x, z)
    local near = CreatePropHPR(tree, x - 2, GetSurfaceHeight(x - 2, z), z, 0, 0, 0)
    WaitTicks(2)
    seen = build('ueb0101', x, z, { wreck, near })
    gate.row(seen.built and seen.asked == 1 and seen.first > 0.3 and not named(seen, wreck),
        'with a tree before the wreck it begins with ' .. tostring(seen.first))
    gate.row(seen.built and table.getn(seen.reclaims) == wanted / 3, 'after ' .. table.getn(seen.reclaims) .. ' reclaimed')
    gate.done()
end)
