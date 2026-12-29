-- Two methods of the engine that only these units call. FAF's Salem is switched to the water
-- with unit:ForceAltFootprint, and every one that a player builds afloat is so when it is
-- finished; its fire beetle goes for its target with navigator:SetDestUnit. Vanilla's Salem has
-- no such switch.
gate.want = 4
gate.ticks = 6000

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    local x, z
    for tz = 100, 860, 20 do
        for tx = 100, 800, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 20, tz - 20, tx + 140, tz + 80)) or {}) == 0 then x, z = tx, tz end
        end
    end
    -- Land all round, and in it a bay that is open to nothing, with a beach in the west.
    FlattenMapRect(x - 30, z - 30, 190, 120, sea + 3)
    for i = 0, 119 do
        FlattenMapRect(x + i, z, 1, 60, sea + 3 - 0.2 * math.max(0, math.min(60, i - 36)))
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 125, z + 65)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(5)
    local function place(id, army, dx, dz)
        return CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    -- Sent up the beach: how shallow the water gets under it, and where it ends.
    local function sail(ship)
        local least = 99
        IssueMove({ ship }, { x + 20, GetSurfaceHeight(x + 20, z + 30), z + 30 })
        within(1200, function()
            local p = ship:GetPosition()
            least = math.min(least, sea - GetTerrainHeight(p[1], p[3]))
            return table.getn(ship:GetCommandQueue()) == 0
        end)
        return least, ship:GetPosition()[1] - x
    end

    local ship = place('urs0201', 'ARMY_1', 105, 30)
    WaitTicks(5)
    local switch = ship:TestToggleCaps('RULEUTC_WeaponToggle') and ship:GetBlueprint().AltFootprint and true or false
    if switch then
        ship:SetScriptBit('RULEUTC_WeaponToggle', true)
        local depth, ends = sail(ship)
        gate.row(depth > 0.5 and ends > 50 and ship:GetCurrentLayer() == 'Water',
            'switched to the water it stops at the beach: never in less than ' .. depth .. ' of water, ' .. ends .. ' from the west')
        ship:SetScriptBit('RULEUTC_WeaponToggle', false)
        IssueClearCommands({ ship })
    else
        gate.row(not ship:GetBlueprint().AltFootprint, 'this Salem has no such switch')
    end
    local _, ends = sail(ship)
    gate.row(ends < 25 and ship:GetCurrentLayer() == 'Land', 'without it the ship walks ashore, to ' .. ends .. ' from the west')
    ship:Destroy()

    local wall, beetle = place('ueb1101', 'ARMY_2', 10, 10), place('xrl0302', 'ARMY_1', 10, 50)
    WaitTicks(10)
    local before = wall:GetHealth()
    IssueAttack({ beetle }, wall)
    local tick = within(600, function() return beetle:BeenDestroyed() or beetle:IsDead() end)
    gate.row(tick, 'a fire beetle that is sent at a building blows up after ' .. tostring(tick) .. ' ticks')
    WaitTicks(5)
    gate.row(wall:BeenDestroyed() or wall:IsDead() or wall:GetHealth() < before, 'and the building has felt it')
    gate.done()
end)
