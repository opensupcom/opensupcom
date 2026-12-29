-- A tank that comes under water is on the Seabed and what hovers there on the Water, however
-- they came (exe 0x00631800 for a new unit and for Warp, 0x006ca040 on the way).
gate.want = 9
gate.ticks = 12000

local TANK, HOVER, WALKER = 'uel0201', 'ual0201', 'uel0001'

local function depth(x, z) return GetSurfaceHeight(x, z) - GetTerrainHeight(x, z) end
local function all(x, z, reach, good)
    for dz = -reach, reach, 3 do
        for dx = -reach, reach, 3 do
            if not good(x + dx, z + dz) then return false end
        end
    end
    return true
end
local function deep(x, z) return depth(x, z) > 6 end
local function dry(x, z) return depth(x, z) < 0.01 and math.abs(GetTerrainHeight(x, z) - GetSurfaceHeight(x, z)) < 0.01 end
local function find(what, good)
    for z = 60, 960, 8 do
        for x = 60, 960, 8 do
            if good(x, z) then return x, z end
        end
    end
    error('no ' .. what)
end

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function gone(...)
    for _, u in arg do
        if type(u) == 'table' and not IsDestroyed(u) then u:Destroy() end
    end
    WaitTicks(3)
end
local function harmless(unit)
    for i = 1, unit:GetWeaponCount() do unit:GetWeapon(i):SetEnabled(false) end
end

ForkThread(function()
    WaitTicks(20)
    local sea_x, sea_z = find('sea', function(x, z) return all(x, z, 30, deep) end)
    local dry_x, dry_z = find('dry ground', function(x, z) return all(x, z, 12, dry) end)

    -- A new unit.
    local want = { [TANK] = 'Seabed', [HOVER] = 'Water', [WALKER] = 'Seabed' }
    local right, text = true, ''
    for bp, wet in want do
        local at_sea, ashore = place(bp, 'ARMY_1', sea_x, sea_z), place(bp, 'ARMY_1', dry_x, dry_z)
        right = right and at_sea:GetCurrentLayer() == wet and ashore:GetCurrentLayer() == 'Land'
        text = text .. string.format(' %s %s and %s', bp, at_sea:GetCurrentLayer(), ashore:GetCurrentLayer())
        gone(at_sea, ashore)
    end
    gate.row(right, 'made at sea and ashore:' .. text)

    -- One that a script moves.
    right, text = true, ''
    for bp, wet in want do
        local unit = place(bp, 'ARMY_1', dry_x, dry_z)
        Warp(unit, Vector(sea_x, 0, sea_z))
        local out = unit:GetCurrentLayer()
        Warp(unit, Vector(dry_x, 0, dry_z))
        local back = unit:GetCurrentLayer()
        right = right and out == wet and back == 'Land'
        text = text .. string.format(' %s %s, then %s', bp, out, back)
        gone(unit)
    end
    gate.row(right, 'put into the sea by a script and back:' .. text)

    -- One that drives out and comes back, and its script hears it.
    local from_x, from_z, way = nil, nil, nil
    find('shore', function(x, z)
        for _, w in { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } do
            local slope = true
            for s = 0, 40, 2 do
                if math.abs(GetTerrainHeight(x + w[1] * s, z + w[2] * s) - GetTerrainHeight(x + w[1] * (s + 1), z + w[2] * (s + 1))) > 0.6 then slope = false end
            end
            if slope and all(x, z, 3, dry) and all(x + w[1] * 40, z + w[2] * 40, 6, function(a, b) return depth(a, b) > 2 end) then
                from_x, from_z, way = x, z, w
                return true
            end
        end
    end)
    local hover = place(HOVER, 'ARMY_1', from_x, from_z)
    local heard = {}
    local shipped = hover.OnLayerChange
    hover.OnLayerChange = function(self, new, old)
        table.insert(heard, old .. '>' .. new)
        return shipped(self, new, old)
    end
    local out = { from_x + way[1] * 40, 0, from_z + way[2] * 40 }
    local wrong = 0
    IssueMove({ hover }, out)
    IssueMove({ hover }, { from_x, 0, from_z })
    for _ = 1, 600 do
        WaitTicks(1)
        local p = hover:GetPosition()
        local d = depth(p[1], p[3])
        -- The edge is a tenth of an ogrid or so below the water, by its blueprint.
        if d > 1.5 and hover:GetCurrentLayer() ~= 'Water' or d <= 0 and hover:GetCurrentLayer() ~= 'Land' then wrong = wrong + 1 end
        if table.getn(hover:GetCommandQueue()) == 0 then break end
    end
    gate.row(wrong == 0 and table.concat(heard, ' ') == 'Land>Water Water>Land',
        string.format('one that hovers out and back hears %s; on the wrong layer in %d ticks', table.concat(heard, ' '), wrong))
    gone(hover)

    -- Who shoots at whom, each beside the other with somebody who sees.
    local eye = CreateUnitHPR('uea0101', 'ARMY_1', sea_x, GetSurfaceHeight(sea_x, sea_z) + 15, sea_z, 0, 0, 0)
    local eye2 = CreateUnitHPR('uea0101', 'ARMY_2', sea_x, GetSurfaceHeight(sea_x, sea_z) + 15, sea_z, 0, 0, 0)
    for _, e in { eye, eye2 } do
        e:SetCanTakeDamage(false)
        IssuePatrol({ e }, { sea_x + 12, 0, sea_z + 8 })
        IssuePatrol({ e }, { sea_x - 12, 0, sea_z - 8 })
    end
    local function trial(shooter, victim, ticks)
        local gun, foe = place(shooter, 'ARMY_1', sea_x - 7, sea_z), place(victim, 'ARMY_2', sea_x + 7, sea_z)
        foe:SetMaxHealth(100000)
        foe:SetHealth(foe, 100000)
        gun:SetCanTakeDamage(false)
        harmless(foe)
        local aimed = 0
        for _ = 1, ticks do
            WaitTicks(1)
            for i = 1, gun:GetWeaponCount() do
                if gun:GetWeapon(i):GetCurrentTarget() == foe then aimed = aimed + 1 break end
            end
        end
        local lost = foe:GetMaxHealth() - foe:GetHealth()
        gone(gun, foe)
        WaitTicks(40) -- for the shots on their way
        return aimed, lost
    end
    local aimed, lost = trial('xal0203', TANK, 150)
    gate.row(aimed == 0 and lost == 0, string.format('a gun for above the water, at a drowned tank: aimed in %d of 150 ticks, %.0f off', aimed, lost))
    aimed, lost = trial('xal0203', HOVER, 150)
    gate.row(aimed > 75 and lost > 0, string.format('at one that hovers there: aimed in %d, %.0f off', aimed, lost))
    aimed, lost = trial(TANK, 'ues0103', 150)
    gate.row(aimed == 0 and lost == 0, string.format('a drowned tank at a ship beside it: aimed in %d, %.0f off', aimed, lost))
    aimed, lost = trial('uas0203', TANK, 300)
    gate.row(aimed > 75 and lost > 0, string.format('a submarine at the drowned tank: aimed in %d of 300, %.0f off', aimed, lost))
    aimed, lost = trial('uas0203', HOVER, 150)
    gate.row(aimed == 0 and lost == 0, string.format('a submarine at one that hovers: aimed in %d of 150, %.0f off', aimed, lost))
    gone(eye, eye2)

    -- A Fatboy may not build under water, but FAF's computers ask the ship and not its factory.
    local fatboy = place('uel0401', 'ARMY_1', sea_x, sea_z)
    WaitTicks(30)
    fatboy:RestoreBuildRestrictions()
    IssueBuildFactory({ fatboy }, TANK, 1)
    local made
    for _ = 1, 1500 do
        ArmyBrains[1]:GiveResource('MASS', 1000)
        ArmyBrains[1]:GiveResource('ENERGY', 10000)
        WaitTicks(1)
        for _, u in ArmyBrains[1]:GetListOfUnits(categories[TANK], false) do
            if not u:IsBeingBuilt() then made = u end
        end
        if made then break end
    end
    WaitTicks(100)
    gate.row(made and made:GetCurrentLayer() == 'Seabed', 'what a Fatboy builds on the sea floor: ' .. (made and made:GetCurrentLayer() or 'nothing'))
    gate.done()
end)
