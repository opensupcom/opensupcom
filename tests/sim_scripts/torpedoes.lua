-- Ships and submarines fight. A torpedo runs under the water and strikes a submarine at its
-- depth; a gun leaves a submerged boat alone and takes a surfaced one; a torpedo defence picks
-- torpedoes (exe 0x005decc2) and stops them.
gate.want = 10
gate.ticks = 4000

local SIZE = 100

-- Squares of open water, at least six deep.
local sites = {}
local function find_sites(want)
    for z = 40, 984 - SIZE, 20 do
        for x = 40, 984 - SIZE, 20 do
            local good = true
            for _, s in sites do
                good = good and (math.abs(s[1] - x) >= SIZE + 40 or math.abs(s[2] - z) >= SIZE + 40)
            end
            for dz = 0, SIZE, 5 do
                for dx = 0, SIZE, 5 do
                    good = good and GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) >= 6
                    if not good then break end
                end
                if not good then break end
            end
            if good then
                table.insert(sites, { x, z })
                if table.getn(sites) == want then return end
            end
        end
    end
    error('only ' .. table.getn(sites) .. ' sites')
end

local function place(bp, army, site, dx, dz)
    local x, z = sites[site][1] + dx, sites[site][2] + dz
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

-- Everything one kind of projectile does.
local function follow(name)
    local class = import('/projectiles/' .. name .. '/' .. name .. '_script.lua').TypeClass
    local seen = { made = 0, wet = 0, entered = 0, highest = -1e9, hits = {}, of = {} }
    local create, impact, enter = class.OnCreate, class.OnImpact, class.OnEnterWater
    class.OnCreate = function(self, inWater)
        seen.made = seen.made + 1
        if inWater then seen.wet = seen.wet + 1 end
        ForkThread(function()
            WaitTicks(3)
            while not self:BeenDestroyed() do
                local p = self:GetPosition()
                seen.highest = math.max(seen.highest, p[2] - GetSurfaceHeight(p[1], p[3]))
                WaitTicks(1)
            end
        end)
        return create(self, inWater)
    end
    class.OnEnterWater = function(self)
        seen.entered = seen.entered + 1
        if enter then return enter(self) end
    end
    class.OnImpact = function(self, kind, target)
        seen.hits[kind] = (seen.hits[kind] or 0) + 1
        return impact(self, kind, target)
    end
    return seen
end

local function told(seen)
    local out = {}
    for kind, n in seen.hits do table.insert(out, kind .. ' ' .. n) end
    table.sort(out)
    return seen.made .. ' made, impacts: ' .. table.concat(out, ', ')
end

local function weapon(unit, label)
    for i = 1, unit:GetWeaponCount() do
        local w = unit:GetWeapon(i)
        if w:GetBlueprint().Label == label then return w end
    end
    error('no weapon ' .. label)
end

ForkThread(function()
    WaitTicks(1)
    find_sites(4)

    -- 1: a submarine against a ship, 2: a ship against a submarine.
    local from_sub, from_ship = follow('TANAnglerTorpedo02'), follow('TANAnglerTorpedo01')
    local hunter = place('ues0203', 'ARMY_1', 1, 30, 30)
    local prey = place('urs0103', 'ARMY_2', 1, 30, 52)
    prey:SetFireState(1)
    local ship = place('ues0201', 'ARMY_1', 2, 30, 30)
    local boat = place('urs0203', 'ARMY_2', 2, 30, 52)
    boat:SetFireState(1)
    local gun = weapon(ship, 'FrontTurret01')
    local full, left, gun_took, surfaced = boat:GetMaxHealth(), boat:GetHealth(), 0, 0
    for tick = 1, 900 do
        WaitTicks(1)
        if tick >= 250 and boat.Dead then break end
        if not boat.Dead then
            left = boat:GetHealth()
            if gun:GetCurrentTarget() == boat then gun_took = gun_took + 1 end
            if boat:GetCurrentLayer() ~= 'Sub' then surfaced = surfaced + 1 end
        end
    end
    gate.row(from_sub.made > 0 and from_sub.wet == from_sub.made and from_sub.entered == 0,
        'submarine: ' .. told(from_sub) .. '; ' .. from_sub.wet .. ' made in the water, ' .. from_sub.entered .. ' heard OnEnterWater')
    gate.row(prey:GetHealth() < prey:GetMaxHealth(), 'the ship has ' .. prey:GetHealth() .. ' of ' .. prey:GetMaxHealth())
    gate.row(from_sub.highest < 0, 'its torpedoes stayed ' .. -from_sub.highest .. ' under')
    gate.row((from_ship.hits.UnitUnderwater or 0) > 0 and left < full,
        'ship: ' .. told(from_ship) .. '; the submarine was last seen with ' .. left .. ' of ' .. full)
    gate.row(surfaced == 0 and gun_took == 0, 'the gun aimed at the submerged boat in ' .. gun_took .. ' ticks')
    gate.row(boat.Dead, 'the submarine died')

    -- 3: surfaced, it is a target for the gun.
    boat = place('urs0203', 'ARMY_2', 2, 30, 55)
    boat:SetFireState(1)
    for i = 1, ship:GetWeaponCount() do -- the torpedoes would sink it first
        local w = ship:GetWeapon(i)
        if w ~= gun then w:SetEnabled(false) end
    end
    IssueDive({ boat })
    for _ = 1, 150 do
        WaitTicks(1)
        if boat:GetCurrentLayer() == 'Water' and gun:GetCurrentTarget() == boat then break end
    end
    gate.row(boat:GetCurrentLayer() == 'Water' and gun:GetCurrentTarget() == boat, 'the gun takes the boat on ' .. boat:GetCurrentLayer())

    -- 4: the same torpedoes against a ship with its torpedo defence off and on.
    -- One boat: against three the defence cannot keep up. The Seraphim destroyer
    -- has one that can catch a torpedo in both games; vanilla's Aeon shots are
    -- slower than what they are after. (It dives, so a hit is of either kind.)
    local torpedo = follow('CANTorpedoNanite01')
    local hunters = { place('urs0203', 'ARMY_2', 3, 36, 70) }
    local guarded = place('xss0201', 'ARMY_1', 3, 36, 44)
    guarded:SetMaxHealth(1000000)
    guarded:SetHealth(guarded, 1000000)
    local defence = weapon(guarded, 'AntiTorpedo')
    for i = 1, guarded:GetWeaponCount() do
        guarded:GetWeapon(i):SetEnabled(false)
    end
    local function on_target() return (torpedo.hits.Unit or 0) + (torpedo.hits.UnitUnderwater or 0) end
    local function struck()
        local made, hits = torpedo.made, on_target()
        IssueAttack(hunters, guarded)
        WaitTicks(300)
        for _, u in hunters do u:SetFireState(1) end
        IssueClearCommands(hunters)
        WaitTicks(80)
        for _, u in hunters do u:SetFireState(0) end
        return torpedo.made - made, on_target() - hits
    end
    local made, hits = struck()
    local lost = made - hits
    gate.row(made > 5 and lost <= 1, 'without defence ' .. hits .. ' of ' .. made .. ' torpedoes struck')
    for i = 1, guarded:GetWeaponCount() do
        local w = guarded:GetWeapon(i)
        if w:GetBlueprint().Label == 'AntiTorpedo' then w:SetEnabled(true) end
    end
    local shots = follow('SANAjelluAntiTorpedo01')
    made, hits = struck()
    gate.row(shots.made > 0, 'the defence fired: ' .. told(shots))
    gate.row(made > 5 and made - hits > lost, 'with it ' .. hits .. ' of ' .. made .. '; all so far: ' .. told(torpedo))
    gate.done()
end)
