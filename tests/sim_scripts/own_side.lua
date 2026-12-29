-- Whose units a script asks for. The word is read without regard to case and a wrong one is an
-- error (exe 0x004d9050, 0x00947f70); without a word the units around a point are everybody's
-- (0x00581e67). The plans of the computer players for land and sea ask for the closest 'enemy'
-- with a small e, and attack what they get.
gate.want = 8
gate.ticks = 2500

-- A square of level ground, or of open water at least six deep.
local function site(size, wet)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    local deep = GetSurfaceHeight(x + dx, z + dz) - ground
                    if wet then good = deep >= 6
                    else good = deep == 0 and math.abs(ground - GetTerrainHeight(x, z)) < 1 end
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
    unit:SetCanTakeDamage(false)
    if army ~= 'ARMY_1' then unit:SetFireState(1) end
    return unit
end
local function clear(list)
    for _, thing in list do if not thing:BeenDestroyed() then thing:Destroy() end end
    WaitTicks(3)
end
local function armies(units)
    local n, text = {}, ''
    for _, unit in units do n[unit:GetArmy()] = (n[unit:GetArmy()] or 0) + 1 end
    for army, count in n do text = text .. ' ' .. count .. ' of army ' .. army end
    return n, text == '' and ' none' or text
end
-- Whom the weapons of these units hold in the next ticks: their own side, the enemy.
local function held(units, ticks)
    local own, foe = 0, 0
    for _ = 1, ticks, 2 do
        WaitTicks(2)
        for _, unit in units do
            for i = 1, unit:GetWeaponCount() do
                local target = unit:GetWeapon(i):GetCurrentTarget()
                if target then
                    if IsAlly(unit:GetArmy(), target:GetArmy()) then own = own + 1 else foe = foe + 1 end
                end
            end
        end
    end
    return own, foe
end
-- What the plan of this platoon is told when it asks for the closest unit. Its units fire
-- at an enemy that is near with or without a plan, so that alone says nothing of the plan.
local function listen(group)
    local ask, heard = group.FindClosestUnit, { calls = 0, units = {} }
    group.FindClosestUnit = function(self, ...)
        heard.calls = heard.calls + 1
        local unit = ask(self, unpack(arg))
        if unit then table.insert(heard.units, unit) end
        return unit
    end
    return heard
end
local function told_right(heard)
    local n, text = armies(heard.units)
    return (n[2] or 0) > 0 and n[2] == table.getn(heard.units), ' asked ' .. heard.calls .. ' times for the closest enemy and got' .. text
end
local function refuses(fn, ...)
    local ok, said = pcall(fn, unpack(arg))
    return not ok and tostring(said)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    -- One army looks round each tick, and knows nothing of what is new before that.
    local found = table.getn(ListArmies()) + 5
    SetAlliance(1, 2, 'Enemy')
    local civilian
    for i, name in ListArmies() do if name == 'NEUTRAL_CIVILIAN' then civilian = i end end
    SetAlliance(1, civilian, 'Neutral')
    WaitTicks(20)
    local function platoon(units)
        local made = brain:MakePlatoon('', '')
        brain:AssignUnitsToPlatoon(made, units, 'Attack', 'None')
        made.PlatoonData = { MaxPlatoonSize = table.getn(units) }
        return made
    end

    -- Three tanks close together, an enemy's and a neutral one farther off.
    local x, z = site(44)
    local eyes = gate.watch(x + 22, z + 22, 40)
    local mine = { place('uel0201', 'ARMY_1', x + 14, z + 20), place('uel0201', 'ARMY_1', x + 17, z + 20), place('uel0201', 'ARMY_1', x + 14, z + 23) }
    local foe, other = place('uel0201', 'ARMY_2', x + 29, z + 20), place('uel0201', 'NEUTRAL_CIVILIAN', x + 15, z + 34)
    WaitTicks(found)
    local all, at = categories.uel0201, { x + 15, 0, z + 21 }
    local group = platoon(mine)
    group:SetPrioritizedTargetList('Attack', { all })
    local good, said = 0, ''
    for _, word in { 'Enemy', 'enemy', 'ENEMY' } do
        local closest, first = group:FindClosestUnit('attack', word, true, all), group:FindPrioritizedUnit('attack', word, true, at, 40)
        if closest == foe then good = good + 1 end
        if first == foe then good = good + 1 end
        said = said .. string.format(' %s: army %s and %s.', word, closest and closest:GetArmy() or 'none', first and first:GetArmy() or 'none')
    end
    gate.row(good == 6, 'a platoon asks for the closest and for the first enemy.' .. said)
    local ally = group:FindClosestUnit('attack', 'ally', true, all)
    gate.row(ally and ally:GetArmy() == 1 and group:FindClosestUnit('attack', 'neutral', true, all) == other, "'ally' is one's own, 'neutral' the civilian's")

    local around, count = moho.aibrain_methods.GetUnitsAroundPoint, moho.aibrain_methods.GetNumUnitsAroundPoint
    local wrong = {
        refuses(group.FindClosestUnit, group, 'attack', 'foe', true, all),
        refuses(group.FindPrioritizedUnit, group, 'attack', 'foe', true, at, 40),
        refuses(around, brain, all, at, 40, 'foe'),
        refuses(count, brain, all, at, 40, 'foe'),
        refuses(SetAlliance, 1, 2, 'foe'),
        refuses(SetAllianceOneWay, 1, 2, 'foe'),
    }
    good = 0
    for i = 1, 6 do if wrong[i] and string.find(wrong[i], "'foe' is none of these", 1, true) then good = good + 1 end end
    gate.row(good == 6 and refuses(around, brain, all, at, 40, nil), good .. ' of 6 refuse a word that is none, and a nil is refused')

    local by, parts = {}, 0
    for _, word in { 'Ally', 'Enemy', 'Neutral' } do
        by[word] = table.getn(around(brain, all, at, 40, word))
        parts = parts + by[word]
        good = count(brain, all, at, 40, word) == by[word] and good
    end
    local everybody = around(brain, all, at, 40)
    local n, text = armies(everybody)
    gate.row(good and by.Ally == 3 and by.Enemy == 1 and by.Neutral == 1 and table.getn(everybody) == parts and count(brain, all, at, 40) == parts and n[2] == 1 and n[civilian] == 1,
        'around a point, without a word:' .. text .. '; the words give ' .. by.Ally .. ', ' .. by.Enemy .. ' and ' .. by.Neutral)

    -- The shipped plan. It begins by asking for the closest enemy, and attacks it.
    local heard = listen(group)
    group:ForkAIThread(group.AttackForceAI)
    local own, theirs = held(mine, 40)
    local right, told = told_right(heard)
    gate.row(right and own == 0 and theirs > 0, 'AttackForceAI' .. told .. '; its platoon holds its own side ' .. own .. ' times and the enemy ' .. theirs .. ' times')
    group:StopAI()
    clear(mine)
    clear({ foe, other })

    -- The storm of a dying Ythotha takes any unit on the ground.
    local ring = {}
    for i, army in { 'ARMY_1', 'ARMY_2', 'ARMY_1', 'ARMY_2', 'ARMY_1', 'ARMY_2' } do
        local turn = i * math.pi / 3
        table.insert(ring, place('uel0201', army, x + 22 + 12 * math.sin(turn), z + 22 + 12 * math.cos(turn)))
    end
    WaitTicks(found)
    local storm = CreateUnitHPR('xsl0402', 'ARMY_1', x + 22, GetSurfaceHeight(x + 22, z + 22), z + 22, 0, 0, 0)
    local weapon, chosen = storm:GetWeapon(1), {}
    local set = weapon.SetTargetEntity
    weapon.SetTargetEntity = function(self, target)
        table.insert(chosen, target)
        return set(self, target)
    end
    WaitTicks(60)
    n, text = armies(chosen)
    gate.row((n[1] or 0) > 0 and (n[2] or 0) > 0, 'a storm of army 1 chose' .. text)
    clear(ring)
    clear({ storm, eyes })

    -- And at sea, with one's own sonar beside the ships.
    x, z = site(92, true)
    eyes = gate.watch(x + 46, z + 46, 60)
    mine = { place('ues0201', 'ARMY_1', x + 24, z + 40), place('ues0201', 'ARMY_1', x + 24, z + 56) }
    local sonar = place('ueb3102', 'ARMY_1', x + 32, z + 48)
    foe = place('urs0201', 'ARMY_2', x + 64, z + 48)
    WaitTicks(found)
    group = platoon(mine)
    heard = listen(group)
    group:ForkAIThread(group.NavalForceAI)
    own, theirs = held(mine, 40)
    right, told = told_right(heard)
    gate.row(right and own == 0 and theirs > 0, 'NavalForceAI' .. told .. '; its ships hold their own side ' .. own .. ' times and the enemy ' .. theirs .. ' times')
    group:StopAI()
    clear(mine)
    clear({ sonar, foe, eyes })

    SetAlliance(1, 2, 'ally')
    local friends = IsAlly(1, 2) and IsAlly(2, 1)
    SetAllianceOneWay(1, 2, 'ALLIANCE_enemy')
    gate.row(friends and IsEnemy(1, 2) and IsAlly(2, 1), 'SetAlliance and SetAllianceOneWay read the same words')
    SetAlliance(1, 2, 'Enemy')
    gate.done()
end)
