-- A blip answers for the unit, not for the ground under it, and lives as retail's does (exe
-- 0x005c7710): a mobile unit's goes when nothing detects it, and a building that has been seen
-- keeps its own, alive or dead, until somebody looks again. OnIntelChange hears every change
-- (0x005c7360).
gate.want = 10
gate.ticks = 4000

local ME = 1
local TURN = 2 * table.getn(ListArmies()) + 3

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local names = { 'IsSeenNow', 'IsSeenEver', 'IsOnRadar', 'IsOnSonar', 'IsOnOmni', 'IsMaybeDead', 'IsKnownFake' }
local function answers(unit)
    local blip = unit:GetBlip(ME)
    if not blip then return 'no blip' end
    local out = ''
    for _, name in names do if blip[name](blip, ME) then out = out .. ' ' .. name end end
    return out
end

ForkThread(function()
    WaitTicks(1)
    SetAlliance(ME, 2, 'Enemy')
    local x, z = site(48)
    local brain, heard = ArmyBrains[ME], {}
    local shipped = brain.OnIntelChange
    brain.OnIntelChange = function(self, blip, kind, on)
        local bp = blip:GetBlueprint()
        table.insert(heard, (bp and bp.BlueprintId or '?') .. ' ' .. kind .. ' ' .. tostring(on))
        if shipped then shipped(self, blip, kind, on) end
    end
    local function events()
        local out = table.concat(heard, ', ')
        heard = {}
        return out
    end

    local function foe(bp, dx, dz)
        local unit = place(bp, 'ARMY_2', x + dx, z + dz)
        unit:SetFireState(1)
        return unit
    end
    local scout = place('uel0201', 'ARMY_1', x + 24, z + 24)
    scout:SetFireState(1)
    local tank, plant = foe('uel0201', 28, 24), foe('ueb1101', 20, 24)
    local found_by = {}
    tank.OnDetectedBy = function(self, army) table.insert(found_by, army) end
    local other = foe('ueb1101', 24, 30)
    WaitTicks(TURN)
    local seen_tank, seen_plant = answers(tank), answers(plant)
    gate.row(seen_tank == ' IsSeenNow IsSeenEver' and seen_plant == seen_tank, 'in sight, tank:' .. seen_tank .. ', building:' .. seen_plant)
    local text = events()
    gate.row(string.find(text, 'uel0201 LOSNow true') and string.find(text, 'ueb1101 LOSNow true'), 'the brain heard: ' .. text)

    gate.row(found_by[1] == ME and not found_by[2], 'the tank heard it was found by army ' .. table.concat(found_by, ', '))

    Warp(scout, Vector(x + 24, GetSurfaceHeight(x + 24, z + 200), z + 200))
    WaitTicks(TURN)
    seen_tank, seen_plant = answers(tank), answers(plant)
    gate.row(seen_tank == 'no blip' and seen_plant == ' IsSeenEver', 'out of sight, tank: ' .. seen_tank .. ', building:' .. seen_plant)
    text = events()
    gate.row(string.find(text, 'uel0201 LOSNow false') and string.find(text, 'ueb1101 LOSNow false'), 'the brain heard: ' .. text)

    -- Found by radar alone: never seen, though the map is explored.
    local fresh = foe('ueb1101', 40, 24)
    local radar = place('ueb3101', 'ARMY_1', x + 24, z + 100)
    WaitTicks(TURN)
    local by_radar = answers(fresh)
    gate.row(by_radar == ' IsOnRadar', 'a new building by radar:' .. by_radar)
    radar:Destroy()
    WaitTicks(TURN)
    by_radar = answers(fresh)
    gate.row(by_radar == 'no blip', 'and without the radar: ' .. by_radar)

    -- A building that goes unseen is still there for all my army knows.
    local blip = plant:GetBlip(ME)
    plant:Destroy()
    WaitTicks(TURN)
    local ghost = plant:GetBlip(ME)
    gate.row(ghost and ghost:IsMaybeDead(ME) and not blip:BeenDestroyed() and ghost:GetBlueprint().BlueprintId == 'ueb1101',
        'gone in the fog: ' .. answers(plant))
    Warp(scout, Vector(x + 24, GetSurfaceHeight(x + 24, z + 24), z + 24))
    WaitTicks(TURN)
    gate.row(not plant:GetBlip(ME) and blip:BeenDestroyed() and other:GetBlip(ME), 'after a look the ghost is ' .. answers(plant))
    gate.row(not scout:GetBlip(ME), 'an army has no blip of its own unit: ' .. answers(scout))
    gate.done()
end)
