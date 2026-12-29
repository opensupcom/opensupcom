-- What is begun and then left falls to pieces, by 0.1 / max(energy, mass, build time) of the
-- whole each tick, off its share built and its health alike. A builder that stays at it, paused
-- or not, keeps it. When no health is left the script hears OnDecayed, which does away with it
-- (exe 0x006afb99).
gate.want = 8
gate.ticks = 4000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(64)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 69, z + 69)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end

    -- A power generator that is built up to `share`, and what its script hears.
    local function begin(row, share)
        local bx, bz = x + 10.5, z + 10.5 + row * 12
        local builder = CreateUnitHPR('uel0105', 'ARMY_1', bx - 4, GetSurfaceHeight(bx - 4, bz), bz, 0, 0, 0)
        WaitTicks(3)
        IssueBuildMobile({ builder }, { bx, GetSurfaceHeight(bx, bz), bz }, 'ueb1101', {})
        for _ = 1, 100 do
            if builder.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local target = builder.UnitBeingBuilt
        local seen, shipped = { decayed = 0 }, target.OnDecayed
        target.OnDecayed = function(self)
            seen.decayed = seen.decayed + 1
            return shipped(self)
        end
        while target:GetFractionComplete() < share do WaitTicks(1) end
        return builder, target, seen
    end
    -- How much of the whole goes in a tick, by its own price.
    local function rate(target)
        local economy = target:GetBlueprint().Economy
        return 0.1 / math.max(economy.BuildCostEnergy, economy.BuildCostMass, economy.BuildTime)
    end
    -- What it loses in some hundred ticks, as a share of the whole.
    local function watch(target)
        local at, share, health = GetGameTick(), target:GetFractionComplete(), target:GetHealth()
        WaitTicks(100)
        return share - target:GetFractionComplete(), (health - target:GetHealth()) / target:GetMaxHealth(),
            (GetGameTick() - at) * rate(target)
    end
    local function near(a, b) return math.abs(a - b) < b * 0.02 end

    local builder, target = begin(0, 0.3)
    IssueClearCommands({ builder })
    WaitTicks(4)
    local share, health, due = watch(target)
    gate.row(near(share, due), 'left alone it loses ' .. share .. ' of the whole, due ' .. due)
    gate.row(near(health, due), 'and of its health ' .. health)
    IssueRepair({ builder }, target)
    WaitTicks(30)
    share = watch(target)
    gate.row(share < 0, 'taken up again it grows, by ' .. -share)
    for _ = 1, 900 do
        if not target:IsBeingBuilt() then break end
        WaitTicks(1)
    end
    share, health = watch(target)
    gate.row(target:GetFractionComplete() == 1 and target:GetHealth() == target:GetMaxHealth(),
        'and finished it stays whole: ' .. target:GetFractionComplete() .. ', ' .. target:GetHealth())

    builder, target = begin(1, 0.2)
    builder:SetPaused(true)
    WaitTicks(4)
    share, health = watch(target)
    gate.row(share == 0 and health == 0 and target:GetFractionComplete() > 0,
        'the job of a builder that is paused loses ' .. share .. ' and ' .. health)

    -- Just begun: the little health it has is gone soon.
    local seen
    builder, target, seen = begin(2, 0.001)
    IssueClearCommands({ builder })
    WaitTicks(2)
    local ticks = target:GetHealth() / target:GetMaxHealth() / rate(target)
    WaitTicks(math.max(1, math.floor(ticks * 0.8)))
    gate.row(not target:BeenDestroyed() and seen.decayed == 0, 'just begun, with health for ' .. ticks .. ' ticks: still there')
    WaitTicks(math.floor(ticks * 0.4) + 5)
    gate.row(target:BeenDestroyed() and seen.decayed == 1, 'then gone: OnDecayed ran ' .. seen.decayed .. ' times')

    -- Its script may take the health (FAF's FastDecayThread).
    builder, target, seen = begin(3, 0.2)
    IssueClearCommands({ builder })
    WaitTicks(4)
    target:AdjustHealth(target, -target:GetMaxHealth())
    WaitTicks(3)
    gate.row(target:BeenDestroyed() and seen.decayed == 1, 'with its health taken away: OnDecayed ran ' .. seen.decayed .. ' times')
    gate.done()
end)
