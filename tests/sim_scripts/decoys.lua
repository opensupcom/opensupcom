-- An army that detects a unit whose Jammer is on is given false blips with it, as many as
-- Intel.JammerBlips says, each somewhere within JamRadius and at that distance for good (exe
-- 0x005c8a50, 0x005c54b8). Guns shoot at them. In sight or in omni range they are known to be
-- false, and they go with the Jammer, also when it goes off because the unit is killed, and
-- with the unit.
gate.want = 11
gate.ticks = 4000

local function away(p, q) return VDist2(p[1], p[3], q[1], q[3]) end
-- Deep water, and level ground about a hundred from it.
local function spots()
    for z = 100, 900, 8 do
        for x = 100, 900, 8 do
            local deep = true
            for d = -6, 6, 3 do
                for e = -6, 6, 3 do
                    deep = deep and GetSurfaceHeight(x + d, z + e) - GetTerrainHeight(x + d, z + e) > 3
                end
            end
            if deep then
                for a = 0, 31 do
                    local px = x + 100 * math.cos(a * math.pi / 16)
                    local pz = z + 100 * math.sin(a * math.pi / 16)
                    local good = px > 40 and pz > 40 and px < 980 and pz < 980
                    for d = -20, 20, 5 do
                        for e = -20, 20, 5 do
                            good = good and GetSurfaceHeight(px + d, pz + e) == GetTerrainHeight(px + d, pz + e)
                                and math.abs(GetTerrainHeight(px + d, pz + e) - GetTerrainHeight(px, pz)) < 3
                        end
                    end
                    if good then return x, z, px, pz end
                end
            end
        end
    end
    error('no shore')
end
local function place(bp, army, x, z)
    local unit = CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    unit:SetCanTakeDamage(false)
    return unit
end

ForkThread(function()
    WaitTicks(1)
    for _, army in { 1, 2 } do ArmyBrains[army]:GiveStorage('Energy', 1000000) end
    ForkThread(function()
        while true do
            for _, army in { 1, 2 } do ArmyBrains[army]:GiveResource('Energy', 1000000) end
            WaitTicks(5)
        end
    end)
    local x, z, px, pz = spots()
    local frigate = place('ues0103', 'ARMY_2', x, z)
    frigate:SetFireState(1)
    frigate:EnableIntel('Jammer')
    local intel = frigate:GetBlueprint().Intel

    -- What the first army hears of blips of the frigate, by radar.
    local seen, heard, brain = {}, 0, ArmyBrains[1]
    local shipped = brain.OnIntelChange
    brain.OnIntelChange = function(self, blip, what, on)
        if on and what == 'Radar' and blip:GetSource() == frigate then
            heard = heard + 1
            table.insert(seen, blip)
        end
        return shipped(self, blip, what, on)
    end
    -- The false ones among them.
    local function fakes()
        local list, at = {}, frigate:GetPosition()
        for _, blip in seen do
            if not blip:BeenDestroyed() and away(blip:GetPosition(), at) > 0.01 then table.insert(list, blip) end
        end
        return list
    end

    local radar = place('ueb3201', 'ARMY_1', px, pz)
    radar:EnableIntel('Radar')
    WaitTicks(60)
    local list = fakes()
    local far = 0
    for _, blip in list do far = math.max(far, away(blip:GetPosition(), frigate:GetPosition())) end
    gate.row(table.getn(list) == intel.JammerBlips and heard == intel.JammerBlips + 1,
        'on radar the frigate is ' .. heard .. ' blips, ' .. table.getn(list) .. ' of them false')
    gate.row(far > 1 and far <= intel.JamRadius.Max, 'none farther away than ' .. far .. ' of ' .. intel.JamRadius.Max)
    local named = 0
    for _, blip in list do
        if blip:GetBlueprint() == frigate:GetBlueprint() and blip:GetArmy() == 2 and not blip:IsKnownFake(1) then named = named + 1 end
    end
    gate.row(named == table.getn(list) and named > 0, named .. ' pass for a frigate of the second army')

    -- They go where it goes.
    local before = {}
    local at = { unpack(frigate:GetPosition()) } -- it hands out one table that goes along
    for i, blip in list do
        local p = blip:GetPosition()
        before[i] = { p[1] - at[1], p[3] - at[3] }
    end
    IssueMove({ frigate }, { x + 5, 0, z + 5 })
    WaitTicks(40)
    local now, moved, kept = frigate:GetPosition(), 0, 0
    moved = away(now, at)
    for i, blip in list do
        local p = blip:GetPosition()
        if math.abs(p[1] - now[1] - before[i][1]) < 0.5 and math.abs(p[3] - now[3] - before[i][2]) < 0.5 then kept = kept + 1 end
    end
    gate.row(moved > 2 and kept == table.getn(list), 'the frigate has moved by ' .. moved .. ' and ' .. kept .. ' of them with it')

    -- Artillery that sees by radar only.
    local guns = {}
    for i = -1, 1 do
        table.insert(guns, place('ueb2303', 'ARMY_1', px + i * 7, pz + 9))
    end
    local function aims(ticks)
        local real, false_ones = 0, 0
        for _ = 1, ticks do
            WaitTicks(2)
            for _, gun in guns do
                local p = gun:GetWeapon(1):GetCurrentTargetPos()
                if p then -- there may be other enemies in range
                    for _, blip in list do
                        if not blip:BeenDestroyed() and away(p, blip:GetPosition()) < 2 then false_ones = false_ones + 1 end
                    end
                    if away(p, frigate:GetPosition()) < 2 then real = real + 1 end
                end
            end
        end
        return real, false_ones
    end
    local real, false_ones = aims(100)
    gate.row(false_ones > 0, 'guns aim at the frigate ' .. real .. ' times and at a false blip ' .. false_ones)

    -- Omni sees through them.
    local omni = place('ueb3104', 'ARMY_1', px, pz - 9)
    omni:EnableIntel('Omni')
    WaitTicks(60)
    local known = 0
    for _, blip in list do if blip:IsKnownFake(1) then known = known + 1 end end
    gate.row(known == table.getn(list) and not frigate:GetBlip(1):IsKnownFake(1), 'under omni ' .. known .. ' are known to be false, the frigate is not')
    -- A gun keeps the target it has, false or not (exe 0x005dfc89); one that looks
    -- for one now does not take a false one.
    for i, gun in guns do
        local p = gun:GetPosition()
        local gx, gz = p[1], p[3]
        gun:Destroy()
        guns[i] = place('ueb2303', 'ARMY_1', gx, gz)
    end
    WaitTicks(60)
    real, false_ones = aims(50)
    gate.row(real > 0 and false_ones == 0, 'and new guns aim at the frigate ' .. real .. ' times and at a false blip ' .. false_ones)
    -- An order is not held to that (exe 0x005df701).
    IssueAttack(guns, list[1])
    WaitTicks(30)
    real, false_ones = aims(50)
    gate.row(false_ones > 0 and list[1]:IsKnownFake(1), 'told to attack a false one they aim at it ' .. false_ones .. ' times')
    omni:Destroy()

    -- Without the Jammer there are none.
    frigate:DisableIntel('Jammer')
    WaitTicks(30)
    gate.row(table.getn(fakes()) == 0 and frigate:GetBlip(1) ~= nil, 'with its Jammer off it has ' .. table.getn(fakes()) .. ' left, and its own')
    frigate:EnableIntel('Jammer')
    WaitTicks(60)
    local again = table.getn(fakes())
    -- Its script turns the Jammer off when it is killed; the hull is there for longer.
    frigate.DeathThread = function() end
    frigate:SetCanBeKilled(true)
    frigate:Kill()
    WaitTicks(30)
    gate.row(frigate:IsDead() and not frigate:BeenDestroyed() and not frigate:IsIntelEnabled('Jammer') and table.getn(fakes()) == 0,
        'killed it has ' .. table.getn(fakes()) .. ' while its hull is there')
    frigate:Destroy()
    WaitTicks(30)
    local left = 0
    for _, blip in seen do if not blip:BeenDestroyed() then left = left + 1 end end
    gate.row(again == intel.JammerBlips and left == 0, 'on again it has ' .. again .. ', and without the frigate there are ' .. left)
    gate.done()
end)
