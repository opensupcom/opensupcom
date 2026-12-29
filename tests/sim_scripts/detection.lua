-- What an army knows about a unit. Eyes, water eyes, radar, sonar and omni each find the layers
-- retail's rule gives them (exe 0x005d1e30), and fields, cloak and a unit's own stealth take
-- away what they may (0x005d1f30). Every sensor and target is a unit of the game. The expected
-- answers come from the target's layer, whatever it turns out to be.
gate.want = 32
gate.ticks = 9000

local ME, FOE = 1, 2
local TURN = 2 * table.getn(ListArmies()) + 3 -- every army has looked twice

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function site(size, water)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground end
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

-- What my army knows of a unit, as letters: Now in sight, Radar, Sonar, Omni.
local function known(unit)
    WaitTicks(TURN)
    local blip = unit:GetBlip(ME)
    if not blip then return '-' end
    return (blip:IsSeenNow(ME) and 'N' or '') .. (blip:IsOnRadar(ME) and 'R' or '') ..
        (blip:IsOnSonar(ME) and 'S' or '') .. (blip:IsOnOmni(ME) and 'O' or '')
end

-- A shipped unit with one of its senses left on, standing where only that one
-- reaches the target.
local senses = {
    { name = 'eyes', letter = 'N', type = 'Vision', bp = 'uel0201', away = 8 },
    { name = 'water eyes', letter = 'N', type = 'WaterVision', bp = 'ues0203', away = 8 },
    { name = 'radar', letter = 'R', type = 'Radar', bp = 'ueb3101', away = 45 },
    { name = 'sonar', letter = 'S', type = 'Sonar', bp = 'ueb3102', away = 45 },
    { name = 'omni', letter = 'O', type = 'Omni', bp = 'ueb3104', away = 45 },
}
local function sensor(sense, x, z)
    local unit = place(sense.bp, 'ARMY_1', x + sense.away, z)
    unit:SetFireState(1)
    for _, other in { 'Vision', 'WaterVision', 'Radar', 'Sonar', 'Omni' } do
        if other ~= sense.type then unit:DisableIntel(other) end
    end
    unit:EnableIntel(sense.type)
    return unit
end
local function finds(sense, layer)
    local under = layer == 'Sub' or layer == 'Seabed'
    if sense.type == 'Vision' or sense.type == 'Radar' then return not under end
    if sense.type == 'WaterVision' then return under end
    if sense.type == 'Sonar' then return under or layer == 'Water' end
    return true
end
local function target(bp, x, z)
    local unit = place(bp, 'ARMY_2', x, z)
    unit:SetFireState(1)
    unit:SetCanTakeDamage(false)
    unit:SetImmobile(true)
    return unit
end

ForkThread(function()
    WaitTicks(1)
    SetAlliance(ME, FOE, 'Enemy')
    -- Vanilla's scripts switch a sensor off when the army runs out of energy.
    for _, army in { ME, FOE } do ArmyBrains[army]:GiveStorage('Energy', 1000000) end
    ForkThread(function()
        while true do
            for _, army in { ME, FOE } do ArmyBrains[army]:GiveResource('Energy', 1000000) end
            WaitTicks(5)
        end
    end)
    local wx, wz = site(64, true)
    local lx, lz = site(64, false)

    -- Layer by sensor.
    local layers = {}
    for _, case in {
        { 'uel0201', lx, lz }, { 'uea0101', lx, lz }, { 'ues0103', wx, wz },
        { 'ues0203', wx, wz }, { 'uel0001', wx, wz },
    } do
        local x, z = case[2] + 8, case[3] + 32
        local unit = target(case[1], x, z)
        for _, sense in senses do
            local eye = sensor(sense, x, z)
            WaitTicks(2)
            local layer = unit:GetCurrentLayer()
            layers[layer] = true
            local got, want = known(unit), finds(sense, layer) and sense.letter or '-'
            gate.row(got == want, sense.name .. ' on a unit on layer ' .. layer .. ': ' .. got .. ', the rule says ' .. want)
            clear({ eye })
        end
        clear({ unit })
    end
    gate.row(layers.Land and layers.Water and (layers.Sub or layers.Seabed), 'the table had land, water and something under it')

    -- What hides a tank on land.
    local x, z = lx + 8, lz + 32
    local radar, omni = sensor(senses[3], x, z), nil
    local tank = target('uel0201', x, z)
    local open = known(tank)
    local field = target('urb4203', x, z + 12)
    field:EnableIntel('RadarStealthField')
    local hidden = known(tank)
    omni = sensor(senses[5], x, z)
    local exposed = known(tank)
    gate.row(open == 'R' and hidden == '-' and exposed == 'RO',
        'a tank by radar ' .. open .. ', beside a stealth field ' .. hidden .. ', with omni there too ' .. exposed)
    clear({ omni, field })

    -- The field of the army that looks hides nothing from itself.
    field = place('urb4203', 'ARMY_1', x, z + 12)
    field:DisableIntel('Vision')
    field:EnableIntel('RadarStealthField')
    open = known(tank)
    gate.row(open == 'R', 'under the stealth field of the army that looks: ' .. open)
    clear({ field, tank })

    -- Its own stealth counts only out of sight, a field always.
    local sneak = target('url0301', x, z)
    sneak:EnableIntel('RadarStealth')
    hidden = known(sneak)
    local eyes = sensor(senses[1], x, z)
    open = known(sneak)
    field = target('urb4203', x, z + 12)
    field:EnableIntel('RadarStealthField')
    local under = known(sneak)
    gate.row(hidden == '-' and open == 'NR' and under == 'N',
        'own radar stealth: by radar ' .. hidden .. ', by radar in sight ' .. open .. ', and under a field ' .. under)
    clear({ field })
    sneak:DisableIntel('RadarStealth')
    sneak:EnableIntel('Cloak')
    hidden = known(sneak)
    omni = sensor(senses[5], x, z)
    exposed = known(sneak)
    gate.row(hidden == 'R' and exposed == 'NRO', 'cloaked: ' .. hidden .. ', with omni ' .. exposed)
    clear({ omni, eyes, sneak, radar })

    -- And a submarine.
    x, z = wx + 8, wz + 32
    local sonar, sub = sensor(senses[4], x, z), target('ues0203', x, z)
    open = known(sub)
    field = target('urb4203', x, z + 12)
    field:EnableIntel('SonarStealthField')
    hidden = known(sub)
    gate.row(open == 'S' and hidden == '-', 'a submarine by sonar ' .. open .. ', beside a sonar stealth field ' .. hidden)
    clear({ field, sub, sonar })

    -- A radar sees nothing before it is finished.
    x, z = lx + 8, lz + 32
    local brain = ArmyBrains[ME]
    brain:GiveStorage('Mass', 100000)
    tank = target('uel0201', x + 45, z)
    local engineer = place('uel0105', 'ARMY_1', x - 6, z)
    WaitTicks(3)
    IssueBuildMobile({ engineer }, { x, GetSurfaceHeight(x, z), z }, 'ueb3101', {})
    local early, built = 0, nil
    for _ = 1, 2000 do
        brain:GiveResource('Mass', 100000)
        built = built or engineer.UnitBeingBuilt
        if built and built:GetFractionComplete() == 1 then break end
        if tank:GetBlip(ME) then early = early + 1 end
        WaitTicks(1)
    end
    open = known(tank)
    gate.row(built and early == 0 and open == 'R',
        'a radar under construction found the tank in ' .. early .. ' ticks, finished: ' .. open)
    clear({ engineer, built, tank })
    gate.done()
end)
