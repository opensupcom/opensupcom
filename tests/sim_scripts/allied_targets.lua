-- A weapon picks its own targets among its army's enemies only: not allies, not neutrals. The
-- owner's own row of the alliance table decides. An attack order may still name a neutral.
gate.want = 8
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
local function place(bp, army, x, z)
    local unit = CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    return unit
end
local function clear(list)
    for _, thing in list do if not thing:BeenDestroyed() then thing:Destroy() end end
    WaitTicks(3)
end
-- The armies of what a unit's first weapon aims at in the next ticks.
local function aimed_at(unit, ticks)
    local seen = {}
    for _ = 1, ticks do
        WaitTicks(2)
        local target = unit:GetWeapon(1):GetCurrentTarget()
        if target then seen[target:GetArmy()] = (seen[target:GetArmy()] or 0) + 1 end
    end
    return seen
end
local function text(seen)
    local out = ''
    for army, n in seen do out = out .. ' army ' .. army .. ' (' .. n .. ')' end
    return out == '' and ' nothing' or out
end

ForkThread(function()
    WaitTicks(1)
    local civilian
    for i, name in ListArmies() do if name == 'NEUTRAL_CIVILIAN' then civilian = i end end
    SetAlliance(1, 2, 'Ally')
    SetAlliance(2, 3, 'Enemy')
    SetAlliance(1, 3, 'Enemy')
    SetAlliance(1, civilian, 'Neutral')
    SetAllianceOneWay(1, 4, 'Enemy')
    SetAllianceOneWay(4, 1, 'Neutral')
    local x, z = site(40)

    -- Hold the others' fire so nothing dies: the question is who is aimed at.
    local function target(army, dx, dz)
        local unit = place('uel0201', army, x + dx, z + dz)
        unit:SetFireState(1)
        unit:SetCanTakeDamage(false)
        return unit
    end
    local gun = place('ueb2101', 'ARMY_1', x + 20, z + 20)
    local ally, neutral = target('ARMY_2', 26, 20), target('NEUTRAL_CIVILIAN', 20, 27)
    local seen = aimed_at(gun, 40)
    gate.row(not next(seen), 'with an ally and a neutral beside it a gun aims at' .. text(seen))
    local enemy = target('ARMY_3', 6, 20)
    seen = aimed_at(gun, 40)
    gate.row(seen[3] and not seen[2] and not seen[civilian], 'with an enemy farther off it aims at' .. text(seen))
    SetAlliance(1, 3, 'Ally')
    WaitTicks(3)
    seen = aimed_at(gun, 20)
    gate.row(not next(seen), 'once that army is an ally, at' .. text(seen))
    SetAlliance(1, 3, 'Enemy')
    clear({ gun, ally, neutral, enemy })

    local mine, theirs = place('uel0201', 'ARMY_1', x + 14, z + 20), place('uel0201', 'ARMY_4', x + 24, z + 20)
    mine:SetCanTakeDamage(false)
    theirs:SetCanTakeDamage(false)
    WaitTicks(5)
    local a, b = 0, 0
    for _ = 1, 40 do
        WaitTicks(2)
        if mine:GetWeapon(1):GetCurrentTarget() then a = a + 1 end
        if theirs:GetWeapon(1):GetCurrentTarget() then b = b + 1 end
    end
    gate.row(a > 0 and b == 0, 'the one that calls the other an enemy aims (' .. a .. '), the one that calls it neutral does not (' .. b .. ')')
    clear({ mine, theirs })

    local tank, bystander = place('uel0201', 'ARMY_1', x + 14, z + 20), target('NEUTRAL_CIVILIAN', 22, 20)
    IssueAttack({ tank }, bystander)
    seen = aimed_at(tank, 40)
    gate.row(seen[civilian], 'ordered to attack a neutral, a tank aims at' .. text(seen))
    IssueClearCommands({ tank })
    WaitTicks(3)
    seen = aimed_at(tank, 20)
    gate.row(not next(seen), 'with the order gone, at' .. text(seen))
    clear({ tank, bystander })

    -- The same for missiles over a missile defence.
    local defence = place('ueb4201', 'ARMY_1', x + 20, z + 20)
    WaitTicks(20)
    local missile = '/projectiles/TIFMissileCruise01/TIFMissileCruise01_proj.bp'
    local function aimed_missile(army)
        local from = target(army, 28, 20)
        local count = 0
        for _ = 1, 5 do
            local shot = gate.send(from, missile, from, 0, 8, 0, 0, 0.1, 0)
            shot:SetVelocity(0)
            shot:SetBallisticAcceleration(0)
            for _ = 1, 10 do
                WaitTicks(2)
                if defence:GetWeapon(1):GetCurrentTarget() then count = count + 1 end
            end
            if not shot:BeenDestroyed() then shot:Destroy() end
        end
        clear({ from })
        return count
    end
    local friendly, hostile = aimed_missile('ARMY_2'), aimed_missile('ARMY_3')
    gate.row(friendly == 0, 'a missile defence aims at an ally\'s missile ' .. friendly .. ' times')
    gate.row(hostile > 0, 'and at an enemy\'s ' .. hostile .. ' times')
    gate.done()
end)
