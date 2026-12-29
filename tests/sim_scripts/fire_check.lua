-- What about its own unit keeps a weapon from firing, whatever it aims at (exe 0x006db700): the
-- unit is Busy, it has to unpack first, the weapon is on the wrong side of the water, the
-- aircraft has landed. And what a unit is ordered to attack is no weapon's target before the
-- unit has closed in on it (0x005fa1f4, 0x005fa4fe).
gate.want = 14
gate.ticks = 6000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function depth(x, z) return GetSurfaceHeight(x, z) - GetTerrainHeight(x, z) end
-- A spot between lo and hi deep, with open water 14 off.
local function water(lo, hi)
    for z = 60, 960, 4 do
        for x = 60, 960, 4 do
            local good = true
            for dz = -2, 2, 2 do
                for dx = -2, 2, 2 do
                    local d = depth(x + dx, z + dz)
                    good = good and d >= lo and d <= hi
                end
            end
            if good then
                for _, way in { { 14, 0 }, { -14, 0 }, { 0, 14 }, { 0, -14 } } do
                    if depth(x + way[1], z + way[2]) > 3 and depth(x + way[1] / 2, z + way[2] / 2) > 0.2 then
                        return x, z, x + way[1], z + way[2]
                    end
                end
            end
        end
    end
    error('no spot between ' .. lo .. ' and ' .. hi)
end
local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
-- A target that does nothing and lasts.
local function dummy(bp, x, z)
    local unit = place(bp, 'ARMY_2', x, z)
    unit:SetCanTakeDamage(false)
    unit:SetFireState(1)
    return unit
end
local function shots(weapon)
    local seen, shipped = { n = 0, landed = 0 }, weapon.OnWeaponFired
    weapon.OnWeaponFired = function(self)
        seen.n = seen.n + 1
        if self.unit:GetCurrentLayer() == 'Land' then seen.landed = seen.landed + 1 end
        return shipped(self)
    end
    return seen
end
-- How often it fires in so many ticks, after ten for what is on its way out.
local function fires(seen, ticks)
    WaitTicks(10)
    local before = seen.n
    WaitTicks(ticks)
    return seen.n - before
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(64)
    gate.watch(x + 32, z + 32, 60)

    local tank = place('uel0201', 'ARMY_1', x + 5, z + 5)
    local near = dummy('ueb1101', x + 19, z + 5)
    local weapon = tank:GetWeapon(1)
    local seen = shots(weapon)
    WaitTicks(40)
    local free = fires(seen, 50)
    -- Its weapon's own script says so all the time, which must not count now.
    local set = tank.SetBusy
    tank.SetBusy = function() end
    set(tank, true)
    local busy = fires(seen, 50)
    local can = weapon:CanFire()
    tank.SetBusy = nil
    tank:SetBusy(false)
    local again = fires(seen, 50)
    gate.row(free > 0 and again > 0 and busy == 0, 'in 50 ticks a tank fires ' .. free .. ' times, while it is busy ' .. busy .. ', then ' .. again)
    gate.row(not can, 'and CanFire says no while it is busy')

    -- An order to attack what is out of range leaves it with what it has.
    local far = dummy('ueb1101', x + 5, z + 55)
    local reach = weapon:GetBlueprint().MaxRadius
    WaitTicks(2)
    local had, lost, shipped = weapon:GetCurrentTarget(), 0, weapon.OnLostTarget
    weapon.OnLostTarget = function(self) lost = lost + 1 return shipped(self) end
    IssueAttack({ tank }, far)
    WaitTicks(8)
    local p = tank:GetPosition()
    gate.row(had == near and weapon:GetCurrentTarget() == near and lost == 0 and VDist2(p[1], p[3], x + 5, z + 55) > reach,
        'told to attack something ' .. VDist2(p[1], p[3], x + 5, z + 55) .. ' away it keeps the near one, OnLostTarget ran ' .. lost .. ' times')
    for _ = 1, 400 do
        WaitTicks(1)
        if weapon:GetCurrentTarget() == far then break end
    end
    p = tank:GetPosition()
    local at = VDist2(p[1], p[3], x + 5, z + 55)
    -- By itself it finds things a little farther off than it shoots.
    local finds = reach * (weapon:GetBlueprint().TrackingRadius or 1)
    gate.row(weapon:GetCurrentTarget() == far and at <= finds and at > reach - 2, 'and takes the other ' .. at .. ' away, and finds things within ' .. finds)
    IssueClearCommands({ tank })

    -- What a script hands over, the other weapon's script hears of.
    local other = place('uel0201', 'ARMY_1', x + 60, z + 60)
    WaitTicks(5)
    local theirs, got = other:GetWeapon(1), 0
    local hears = theirs.OnGotTarget
    theirs.OnGotTarget = function(self) got = got + 1 return hears(self) end
    weapon:SetTargetEntity(far)
    weapon:TransferTarget(theirs)
    gate.row(theirs:GetCurrentTarget() == far and got == 1, 'TransferTarget: OnGotTarget ran ' .. got .. ' times')
    tank:Destroy()
    other:Destroy()

    -- Artillery that has to unpack fires only while its script holds it still.
    local gun = place('uel0304', 'ARMY_1', x + 5, z + 5)
    weapon = gun:GetWeapon(1)
    seen = shots(weapon)
    for _ = 1, 400 do
        if seen.n > 0 then break end
        WaitTicks(1)
    end
    gate.row(seen.n > 0 and gun:IsUnitState('Immobile'), 'artillery has fired ' .. seen.n .. ' and is immobile')
    set = gun.SetImmobile
    gun.SetImmobile = function() end
    set(gun, false)
    local loose = fires(seen, 250)
    gate.row(loose == 0 and weapon:GetCurrentTarget() ~= nil, 'not immobile it fires ' .. loose .. ' times, with a target')
    gun.SetImmobile = nil
    gun:SetImmobile(true)
    local held = fires(seen, 250)
    gate.row(held > 0, 'immobile again ' .. held)
    gun:Destroy()
    near:Destroy()
    far:Destroy()

    -- The cannon of a commander works above the water only.
    local function wade(lo, hi)
        local wx, wz, sx, sz = water(lo, hi)
        gate.watch(sx, sz, 30)
        local commander, ship = place('uel0001', 'ARMY_1', wx, wz), dummy('ues0103', sx, sz)
        local cannon
        for i = 1, commander:GetWeaponCount() do
            if commander:GetWeapon(i):GetBlueprint().Label == 'RightZephyr' then cannon = commander:GetWeapon(i) end
        end
        local fired = shots(cannon)
        local count = fires(fired, 150)
        local aims, layer = cannon:GetCurrentTarget() == ship, commander:GetCurrentLayer()
        local only = cannon:GetBlueprint().AboveWaterFireOnly
        commander:Destroy()
        ship:Destroy()
        WaitTicks(5)
        return count, aims, layer, only
    end
    local count, aims, layer, only = wade(0.4, 1.0)
    gate.row(only and layer == 'Seabed' and count > 0, 'a commander that wades on layer ' .. layer .. ' fires ' .. count .. ' times')
    count, aims, layer = wade(8, 40)
    gate.row(layer == 'Seabed' and aims and count == 0, 'one that is under aims and fires ' .. count .. ' times')

    -- An aircraft on the ground.
    local gunship = place('uea0203', 'ARMY_1', x + 20, z + 20)
    for _ = 1, 300 do
        if gunship:GetCurrentLayer() == 'Land' then break end
        WaitTicks(1)
    end
    local landed = gunship:GetCurrentLayer()
    seen = shots(gunship:GetWeapon(1))
    near = dummy('ueb1101', x + 30, z + 20)
    WaitTicks(80)
    gate.row(landed == 'Land' and gunship:GetWeapon(1):GetCurrentTarget() ~= nil and seen.landed == 0,
        'a gunship on layer ' .. landed .. ' has a target and fires ' .. seen.landed .. ' times from the ground')
    gunship:Destroy()
    near:Destroy()

    -- An interceptor takes its target where it engages it.
    local prey = place('uea0107', 'ARMY_2', x + 32, z + 32)
    prey:SetCanTakeDamage(false)
    prey:SetFireState(1)
    local spot = { x + 32, 0, z + 32 }
    ForkThread(function()
        while not prey:BeenDestroyed() do
            IssueClearCommands({ prey })
            IssueMove({ prey }, spot)
            WaitTicks(10)
        end
    end)
    local side = x > 512 and -1 or 1
    local hunter = place('uea0102', 'ARMY_1', x + 32 + side * 200, z + 32)
    WaitTicks(5)
    weapon = hunter:GetWeapon(1)
    local bp = hunter:GetBlueprint()
    local engages = math.max(bp.Air.EngageDistance, weapon:GetBlueprint().MaxRadius)
    IssueAttack({ hunter }, prey)
    WaitTicks(3)
    local early = weapon:GetCurrentTarget()
    at = nil
    for _ = 1, 400 do
        if weapon:GetCurrentTarget() == prey then
            local a, b = hunter:GetPosition(), prey:GetPosition()
            at = VDist2(a[1], a[3], b[1], b[3])
            break
        end
        WaitTicks(1)
    end
    gate.row(early == nil, 'an interceptor sent at something 200 away has no target yet')
    -- It looks and is looked at in different ticks: two of flight.
    gate.row(at and at <= engages + bp.Air.MaxAirspeed * 0.2 and at > engages - bp.Air.MaxAirspeed * 0.5,
        'and has it from ' .. tostring(at) .. ' away; it engages at ' .. engages)
    seen = shots(weapon)
    for _ = 1, 300 do
        if seen.n > 0 then break end
        WaitTicks(1)
    end
    gate.row(seen.n > 0, 'then it fires')
    gate.done()
end)
