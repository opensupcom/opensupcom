-- An aircraft falls when it dies in the air, and only then (exe 0x006c5bca: dead, and in the
-- Air layer or a transport that hovers; one that is still being built does not move at all,
-- Moho 0x102986e9). A parked one, and one in its factory, die like a tank: their script has its
-- own way and is told of no impact.
gate.want = 14
gate.ticks = 3000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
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
    local x, z = site(60)
    WaitTicks(20)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    -- Counts what the engine tells `unit` of.
    local function watch(unit)
        local seen = { impacts = 0 }
        local shipped = unit.OnImpact
        unit.OnImpact = function(self, with)
            seen.impacts = seen.impacts + 1
            return shipped(self, with)
        end
        return seen
    end
    local function wrecks(at)
        local n = 0
        for _, thing in GetReclaimablesInRect(Rect(at[1] - 4, at[3] - 4, at[1] + 4, at[3] + 4)) or {} do
            if thing.IsWreckage or string.find(string.lower(thing:GetBlueprint().BlueprintId or ''), 'wreckage') then
                n = n + 1
            end
        end
        return n
    end
    local function gone(unit) return within(300, function() return unit:BeenDestroyed() end) end

    local parked = place('uea0101', 15, 30)
    gate.row(within(300, function() return parked:GetCurrentLayer() == 'Land' end), 'one is parked')
    local at = parked:GetPosition()
    at = { at[1], at[2], at[3] }
    local seen = watch(parked)
    parked:Kill()
    gate.row(gone(parked), 'killed there, it goes')
    WaitTicks(20)
    gate.row(seen.impacts == 0, 'and was told of no impact: ' .. seen.impacts)
    gate.row(wrecks(at) == 1, 'it leaves one wreck: ' .. wrecks(at))

    local flying = place('uea0101', 45, 30)
    flying.DestroyNoFallRandomChance = 1 -- vanilla lets half of them burst in the air instead
    IssueMove({ flying }, { x + 45, 0, z + 5 })
    gate.row(within(100, function()
        return flying:GetCurrentLayer() == 'Air' and
            flying:GetPosition()[2] > GetSurfaceHeight(flying:GetPosition()[1], flying:GetPosition()[3]) + 3
    end), 'another is in the air')
    seen = watch(flying)
    flying:Kill()
    gate.row(gone(flying) and seen.impacts == 1, 'killed there, it falls and hits the ground once: ' .. seen.impacts)

    local factory = place('ueb0102', 20, 50)
    IssueBuildFactory({ factory }, 'uea0101', 1)
    local unfinished
    gate.row(within(200, function()
        unfinished = factory:GetFocusUnit()
        return unfinished and not unfinished:IsDead() and unfinished:GetFractionComplete() > 0.02
    end) and unfinished:GetFractionComplete() < 1, 'a third is being built')
    seen = watch(unfinished)
    -- Half the time vanilla's script leaves it to a fall that the engine does not
    -- give a unit that is being built, and the body stays: retail's own fault,
    -- which FAF's script avoids. Here its other half.
    unfinished.DestroyNoFallRandomChance = 0
    unfinished:Kill()
    gate.row(gone(unfinished), 'killed in its factory, it goes')
    gate.row(seen.impacts == 0, 'and was told of no impact: ' .. seen.impacts)

    -- FAF hands a parked transport to a projectile of its own that falls beside it.
    local transport = place('uea0107', 45, 50)
    gate.row(within(300, function() return transport:GetCurrentLayer() == 'Land' end), 'a transport is parked')
    transport:Kill()
    gate.row(gone(transport), 'and goes when it is killed')

    -- One that stands among trees: the projectile falls through them, as every shot
    -- does (exe 0x00503d00 looks in the tables of the units and of the shots and
    -- shields, not in that of the props). It would take itself away at a tree and
    -- leave the body.
    transport = place('uea0107', 45, 20)
    gate.row(within(300, function() return transport:GetCurrentLayer() == 'Land' end), 'another is parked')
    local stand = transport:GetPosition()
    local trees = CreatePropHPR('/env/evergreen/props/trees/groups/pine06_groupa_prop.bp', stand[1], stand[2], stand[3], 0, 0, 0)
    gate.row(trees and not trees:BeenDestroyed(), 'with trees about it')
    transport:Kill()
    gate.row(gone(transport), 'and goes as well')
    gate.done()
end)
