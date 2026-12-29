-- A collision beam strikes every CollisionCheckInterval + 1 ticks.
gate.want = 3
gate.ticks = 2000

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
-- The ticks between the strikes of a beam that stays on. A continuous one is
-- cast once more as it starts, by SetBeamFx, which is a gap of none.
local function watch(beam)
    local seen = { last = nil, gaps = {}, n = 0 }
    local shipped = beam.OnImpact
    beam.OnImpact = function(self, kind, target)
        local now = GetGameTick()
        if seen.last then
            seen.gaps[now - seen.last] = (seen.gaps[now - seen.last] or 0) + 1
            seen.n = seen.n + 1
        end
        seen.last = now
        return shipped(self, kind, target)
    end
    return seen
end
local function steady(seen, gap)
    local first = seen.gaps[0] or 0
    return seen.n > 5 and first <= 1 and (seen.gaps[gap] or 0) + first == seen.n
end
local function text(gaps)
    local out = ''
    for gap, n in gaps do out = out .. ' ' .. gap .. ' (' .. n .. ' times)' end
    return out
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(50)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local spider = place('url0402', 'ARMY_1', 20, 20)
    local target = place('ueb1101', 'ARMY_2', 35, 20)
    target:SetCanTakeDamage(false)
    local weapon
    for i = 1, spider:GetWeaponCount() do
        if spider:GetWeapon(i).Label == 'MainGun' then weapon = spider:GetWeapon(i) end
    end
    local seen = watch(weapon.Beams[1].Beam)
    WaitTicks(150)
    local bp = weapon:GetBlueprint()
    local want = math.floor(bp.BeamCollisionDelay * 10) + 1
    gate.row(steady(seen, want),
        'the Monkeylord\'s beam, delay ' .. bp.BeamCollisionDelay .. ': ticks between strikes' .. text(seen.gaps))

    local CollisionBeam = import('/lua/sim/CollisionBeam.lua').CollisionBeam
    for _, interval in { 0, 3 } do
        local beam = CollisionBeam {
            Weapon = weapon, BeamBone = 0, OtherBone = weapon.Beams[1].Muzzle, CollisionCheckInterval = interval,
        }
        beam:SetParentWeapon(weapon)
        beam.FxBeam = { '/effects/emitters/build_beam_01_emit.bp' }
        seen = watch(beam)
        beam:Enable()
        WaitTicks(60)
        beam:Disable()
        gate.row(steady(seen, interval + 1),
            'one with an interval of ' .. interval .. ': ticks between strikes' .. text(seen.gaps))
        beam:Destroy()
    end
    gate.done()
end)
