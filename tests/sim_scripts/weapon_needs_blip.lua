-- A weapon looks for targets among what its army knows of (exe 0x005de657): an enemy in range
-- that nobody detects is left alone, and shot once a radar finds it. A building stays a target
-- after it has been seen. Left alone too are BENIGN units and those off the playable area. An
-- attack order needs no blip.
gate.want = 8
gate.ticks = 6000

local ME = 1
local TURN = 2 * table.getn(ListArmies()) + 3

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function site(size)
    for z = 80, 904 - size, 8 do
        for x = 80, 904 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 3
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function clear(list)
    for _, thing in list do if not thing:BeenDestroyed() then thing:Destroy() end end
    WaitTicks(TURN)
end

ForkThread(function()
    WaitTicks(1)
    SetAlliance(ME, 2, 'Enemy')
    local x, z = site(48)
    -- The gun reaches farther than it sees.
    local gun = place('ueb2301', 'ARMY_1', x + 8, z + 20)
    gun:SetImmobile(true)
    gun:SetCanTakeDamage(false)
    local weapon = gun:GetWeapon(1)
    local range = weapon:GetBlueprint().MaxRadius
    local eyes = gun:GetBlueprint().Intel.VisionRadius
    local away = math.min(range - 2, eyes + 6)
    local function foe(bp)
        local unit = place(bp, 'ARMY_2', x + 8 + away, z + 20)
        unit:SetFireState(1)
        unit:SetCanTakeDamage(false)
        unit:SetImmobile(true)
        return unit
    end
    local shots = 0
    local shipped = weapon.OnWeaponFired
    weapon.OnWeaponFired = function(self) shots = shots + 1 if shipped then shipped(self) end end
    local function fires(ticks)
        WaitTicks(TURN)
        shots = 0
        WaitTicks(ticks or 80)
        return shots
    end

    local tank = foe('uel0201')
    local blind = fires()
    gate.row(blind == 0 and away > eyes + 2 and away < range, 'a tank at ' .. away .. ' (sight ' .. eyes .. ', range ' .. range .. ') that nobody detects: ' .. blind .. ' shots')
    IssueAttack({ gun }, tank)
    local ordered = fires(120)
    IssueClearCommands({ gun })
    WaitTicks(20)
    local again = fires()
    gate.row(ordered > 0 and again == 0, 'ordered to attack it: ' .. ordered .. ', with the order gone: ' .. again)

    local radar = place('ueb3101', 'ARMY_1', x + 8, z + 34)
    local found = fires()
    gate.row(found > 0, 'with a radar: ' .. found)
    local field = place('urb4203', 'ARMY_2', x + 8 + away, z + 30)
    field:EnableIntel('RadarStealthField')
    local hidden = fires()
    gate.row(hidden == 0, 'under a stealth field: ' .. hidden)
    clear({ field })

    -- Off the playable area, except in the air.
    local all = { 0, 0, ScenarioInfo.size[1], ScenarioInfo.size[2] }
    SetPlayableRect(0, 0, x + 4 + away, all[4])
    local outside = fires()
    SetPlayableRect(all[1], all[2], all[3], all[4])
    local back = fires()
    gate.row(outside == 0 and back > 0, 'outside the playable area: ' .. outside .. ', and in it: ' .. back)
    clear({ tank })

    local benign = foe('xec8012')
    local spared = fires()
    gate.row(EntityCategoryContains(categories.BENIGN, benign) and spared == 0, 'at a BENIGN house: ' .. spared)
    clear({ benign, radar })

    -- A building in the fog, before and after somebody had a look.
    local plant = foe('ueb1101')
    blind = fires()
    local scout = place('uel0201', 'ARMY_1', x + 8 + away, z + 26)
    scout:SetFireState(1)
    WaitTicks(TURN)
    clear({ scout })
    local remembered = fires()
    gate.row(blind == 0 and remembered > 0, 'at a building nobody has seen: ' .. blind .. ', after a scout has been there: ' .. remembered)
    gate.row(not plant:GetBlip(ME):IsSeenNow(ME), 'which is out of sight again')
    gate.done()
end)
