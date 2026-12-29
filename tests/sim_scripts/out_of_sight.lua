-- What a player's order is at does not go when the army loses sight of it. All armies share one
-- blip for each unit, and it goes with its unit (exe 0x005c61c0). So who can walk goes on, to
-- where the unit really is; only what cannot walk gives up an attack on what its army knows
-- nothing of (0x005df6c5). If the unit dies out there, the others go to where that was, until
-- they could shoot.
gate.want = 9
gate.ticks = 9000

local TURN = 2 * table.getn(ListArmies()) + 3
local X, Z = 230, 780 -- the middle of a wide piece of land
local function alive(u) return u and not u:BeenDestroyed() and not u:IsDead() end
local function place(id, army, dx, dz)
    local x, z = X + dx, Z + dz
    local u = CreateUnitHPR(id, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    if army == 'ARMY_2' then
        u:SetFireState(1)
        for i = 1, u:GetWeaponCount() do u:GetWeapon(i):SetEnabled(false) end
    else
        u:SetCanTakeDamage(false)
    end
    return u
end
local function apart(a, b)
    local p, q = a:GetPosition(0), b:GetPosition(0)
    return VDist2(p[1], p[3], q[1], q[3])
end
local function orders(u) return table.getn(u:GetCommandQueue()) end
local function clear(list)
    for _, u in list do if not u:BeenDestroyed() then u:Destroy() end end
    WaitTicks(TURN)
end

-- An enemy on the radar, an order at it, and the radar is gone.
local function lost(command, mine, foe)
    local radar = place('ueb3101', 'ARMY_1', 0, 40)
    WaitTicks(TURN + 30)
    local known = foe:GetBlip(1) ~= nil
    gate.order(mine, command, X, Z, foe)
    WaitTicks(5)
    local told = true
    for _, u in mine do told = told and orders(u) == 1 end
    radar:Destroy()
    WaitTicks(TURN)
    return known and told and not foe:GetBlip(1)
end

ForkThread(function()
    WaitTicks(5)
    SetAlliance(1, 2, 'Enemy')
    FlattenMapRect(X - 90, Z - 60, 180, 130, GetSurfaceHeight(X, Z))
    for _, thing in GetReclaimablesInRect(Rect(X - 90, Z - 60, X + 90, Z + 70)) or {} do if IsProp(thing) then thing:Destroy() end end
    WaitTicks(5)

    -- Tanks, at one that goes on behind the veil.
    local foe, tanks = place('uel0201', 'ARMY_2', 0, 0), { place('uel0201', 'ARMY_1', -70, 0), place('uel0201', 'ARMY_1', -70, 6) }
    local dark = lost('Attack', tanks, foe)
    gate.row(dark and orders(tanks[1]) == 1 and orders(tanks[2]) == 1, 'the contact is lost, and ' .. orders(tanks[1]) + orders(tanks[2]) .. ' of 2 tanks still have their order')
    IssueMove({ foe }, { X + 40, GetSurfaceHeight(X + 40, Z + 40), Z + 40 })
    local blind = 0
    for _ = 1, 900 do
        WaitTicks(1)
        if not alive(foe) then break end
        if not foe:GetBlip(1) then blind = blind + 1 end
    end
    gate.row(not alive(foe) and blind > 50, 'after ' .. blind .. ' ticks out of sight they have found it where it went: ' .. (alive(foe) and 'it lives' or 'it is dead'))
    WaitTicks(20)
    gate.row(orders(tanks[1]) == 0 and orders(tanks[2]) == 0, 'and their order is over')
    clear(tanks)

    -- One that dies out there.
    foe, tanks = place('uel0201', 'ARMY_2', 20, 0), { place('uel0201', 'ARMY_1', -70, 0) }
    local shots, gun = 0, tanks[1]:GetWeapon(1)
    local shipped = gun.OnWeaponFired
    gun.OnWeaponFired = function(self) shots = shots + 1 return shipped(self) end
    dark = lost('Attack', tanks, foe)
    local at = { unpack(foe:GetPosition(0)) }
    foe:Destroy()
    WaitTicks(5)
    local kept = orders(tanks[1])
    local ticks = 0
    while orders(tanks[1]) > 0 and ticks < 900 do WaitTicks(1) ticks = ticks + 1 end
    local p, reach = tanks[1]:GetPosition(0), gun:GetBlueprint().MaxRadius
    local away = VDist2(p[1], p[3], at[1], at[3])
    gate.row(dark and kept == 1 and away < reach and away > reach - 4 and shots == 0, 'one that is gone out there: the tank goes on until it is ' .. away .. ' away, its reach is ' .. reach .. ', and shoots ' .. shots .. ' times')
    clear(tanks)

    -- What cannot walk.
    foe = place('uel0201', 'ARMY_2', 30, 0)
    foe:SetCanTakeDamage(false)
    local tower = place('ueb2303', 'ARMY_1', -40, 0)
    tower:GetWeapon(1):SetFiringRandomness(0)
    shots = 0
    gun = tower:GetWeapon(1)
    local fired = gun.OnWeaponFired
    gun.OnWeaponFired = function(self) shots = shots + 1 return fired(self) end
    dark = lost('Attack', { tower }, foe)
    gate.row(dark and orders(tower) == 0, 'artillery that stands gives its order up with the contact: ' .. orders(tower) .. ' left')
    -- But a building that has been seen is remembered, and shot at.
    local plant = place('ueb1101', 'ARMY_2', 30, 10)
    plant:SetMaxHealth(100000)
    plant:SetHealth(plant, 100000)
    local scout = place('uel0101', 'ARMY_1', 24, 10)
    WaitTicks(TURN)
    scout:Destroy()
    WaitTicks(TURN)
    gate.order({ tower }, 'Attack', X, Z, plant)
    WaitTicks(300)
    gate.row(orders(tower) == 1 and plant:GetHealth() < 100000, 'a building in the fog it goes on shooting at: ' .. 100000 - plant:GetHealth() .. ' off')
    clear({ tower, plant, foe })

    -- By hand, and from the air.
    for _, one in { { 'uel0105', 'Reclaim' }, { 'uel0105', 'Capture' }, { 'uea0203', 'Attack' } } do
        local id, command = unpack(one)
        foe = place('uel0201', 'ARMY_2', 20, 0)
        local u = place(id, 'ARMY_1', -60, 0)
        dark = lost(command, { u }, foe)
        local was = orders(u)
        for _ = 1, 1200 do
            WaitTicks(1)
            if not alive(foe) or foe:GetArmy() == 1 then break end
        end
        gate.row(dark and was == 1 and (not alive(foe) or foe:GetArmy() == 1), id .. ' is to ' .. command .. ' it and loses sight of it: it has ' .. was .. ' order and ' .. (alive(foe) and 'has not done it' or 'does it'))
        clear({ u, foe })
        for _, left in GetUnitsInRect(Rect(X - 90, Z - 60, X + 90, Z + 70)) or {} do if not left:BeenDestroyed() then left:Destroy() end end
    end
    gate.done()
end)
