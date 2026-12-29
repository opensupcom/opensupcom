-- Who has to give way is no obstacle. A route heeds those who stand still, but not one that
-- would have to give way (exe 0x00635ae2, FAF 0x0062eea0): it is walked up to and pushed.
-- Between two units that is settled by 0x006af810, where who is Moving gives way to who stands
-- about. And only a move task makes a unit Moving (0x0061ec9f, 0x0061fdb1): whoever is on an
-- attack-move, on patrol or on guard is not. Those of its own army that have to give way are
-- asked to step aside (0x005da493).
gate.want = 6
gate.ticks = 6000

-- Level dry ground w by d with nobody on it, further on in z than any found before.
local below = 40
local function site(w, d)
    for z = below, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 2 do
                for dx = 0, w, 2 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    if GetSurfaceHeight(x + dx, z + dz) ~= ground
                        or math.abs(ground - GetTerrainHeight(x, z)) > 0.5 then good = false break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x, z, x + w, z + d)) or {}) == 0 then
                below = z + d + 8
                for _, prop in GetReclaimablesInRect(Rect(x - 4, z - 4, x + w + 4, z + d + 4)) or {} do
                    if IsProp(prop) then prop:Destroy() end
                end
                return x, z
            end
        end
    end
    error('no site')
end
local function at(x, z) return { x, GetSurfaceHeight(x, z), z } end
local function place(bp, x, z)
    local p = at(x, z)
    return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
end
local function away(unit, x, z)
    local p = unit:GetPosition()
    return math.sqrt((p[1] - x) * (p[1] - x) + (p[3] - z) * (p[3] - z))
end
local function orders(unit) return table.getn(unit:GetCommandQueue()) end

-- Open water w by d with nobody on it.
local function water(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    if GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) < 3.5 then good = false break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x, z, x + w, z + d)) or {}) == 0 then return x, z end
        end
    end
    error('no water')
end

ForkThread(function()
    WaitTicks(1)
    for _, army in ListArmies() do
        if army ~= 'ARMY_1' then SetAlliance('ARMY_1', army, 'Ally') end
    end
    -- In the middle of a crowd that has nothing to do: on a move it gives up where it
    -- stands, on any other order it presses on.
    for _, case in {
        { 'a move', IssueMove }, { 'an attack-move', IssueAggressiveMove }, { 'patrol', IssuePatrol },
        { 'an attack-move, second kind', IssueAggressiveMove, 'uel0303' }, { 'a move, second kind', IssueMove, 'uel0303' },
    } do
        local x, z = site(40, 60)
        local shut_in = place(case[3] or 'url0304', x + 20, z + 10)
        for dz = -5, 5 do
            for dx = -5, 5 do
                if math.max(math.abs(dx), math.abs(dz)) > 1 then place('uel0106', x + 20 + dx * 1.1, z + 10 + dz * 1.1) end
            end
        end
        WaitTicks(30)
        case[2]({ shut_in }, at(x + 20, z + 50))
        local most = 0
        for _ = 1, 400 do
            WaitTicks(1)
            most = math.max(most, away(shut_in, x + 20, z + 10))
        end
        if case[2] == IssueMove then
            gate.row(most < 0.5 and orders(shut_in) == 0, 'shut in, it does not stir on ' .. case[1] .. ': ' .. most)
        else
            gate.row(most > 1, 'on ' .. case[1] .. ' it presses on: ' .. most)
        end
    end
    -- Ships do not push each other. A battleship on an attack-move has idle frigates step
    -- aside, and nobody sails through anybody.
    local x, z = water(48, 90)
    local large, small, was = place('ues0302', x + 24, z + 8), {}, {}
    for k = -2, 2 do table.insert(small, place('ues0103', x + 24 + 5 * k, z + 45)) end
    WaitTicks(20)
    for i, ship in small do was[i] = ship:GetPosition() was[i] = { was[i][1], was[i][3] } end
    IssueAggressiveMove({ large }, at(x + 24, z + 82))
    local nearest, aside = 1e9, 0
    for _ = 1, 500 do
        WaitTicks(1)
        for i, ship in small do
            local p = large:GetPosition()
            nearest = math.min(nearest, away(ship, p[1], p[3]))
            aside = math.max(aside, away(ship, was[i][1], was[i][2]))
        end
    end
    local wide = (large:GetBlueprint().SizeX + small[1]:GetBlueprint().SizeX) / 2
    gate.row(aside > 1 and nearest > wide and away(large, x + 24, z + 82) < 5,
        'frigates step aside for a battleship: ' .. aside .. ', and it passes them at ' .. nearest .. ', wider than ' .. wide)
    gate.done()
end)
