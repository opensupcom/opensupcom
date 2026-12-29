-- An order to launch a missile is a task (exe 0x00611e60). What cannot move gives up on a
-- target out of its reach, what can goes there; an empty silo builds a missile for it; and the
-- order is over when the launcher has closed again, so that the next one waits its turn. A
-- launcher that is stunned launches when it has come to.
gate.want = 12
gate.ticks = 8000

local function site(w, d, water)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function orders(unit) return table.getn(unit:GetCommandQueue()) end
local function spot(x, z) return { x, GetSurfaceHeight(x, z), z } end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(20, 20, false)
    local silo = place('ueb2108', x + 10, z + 10)
    silo:SetAutoMode(false)
    local weapon = silo:GetWeapon(1)
    local reach, least = weapon:GetBlueprint().MaxRadius, weapon:GetBlueprint().MinRadius
    -- Where there is room for a target on the map, seen from here.
    local side = x < 500 and 1 or -1
    WaitTicks(20)
    silo:GiveTacticalSiloAmmo(3)
    IssueTactical({ silo }, spot(x + 10 + side * (reach + 5), z + 10))
    WaitTicks(60)
    gate.row(silo:GetTacticalSiloAmmoCount() == 3 and orders(silo) == 0,
        'at something out of its reach of ' .. reach .. ' it launches ' .. 3 - silo:GetTacticalSiloAmmoCount() .. ', orders left: ' .. orders(silo))
    IssueTactical({ silo }, spot(x + 10 + side * (least - 5), z + 10))
    WaitTicks(60)
    gate.row(least > 5 and silo:GetTacticalSiloAmmoCount() == 3 and orders(silo) == 0,
        'at something nearer than ' .. least .. ': ' .. 3 - silo:GetTacticalSiloAmmoCount())

    -- Two orders are two missiles, the second when the first is through.
    IssueTactical({ silo }, spot(x + 10 + side * (reach - 20), z + 10))
    IssueTactical({ silo }, spot(x + 10 + side * (reach - 40), z + 10))
    local first, both, open
    for i = 1, 900 do
        WaitTicks(1)
        if silo:IsUnitState('Busy') then open = true end
        if not first and silo:GetTacticalSiloAmmoCount() == 2 then first = orders(silo) end
        if silo:GetTacticalSiloAmmoCount() == 1 and orders(silo) == 0 then both = i break end
    end
    gate.row(open and first == 2, 'the first missile leaves while its order is still there: ' .. tostring(first) .. ' orders')
    gate.row(both ~= nil, 'and then the second, all over after ' .. tostring(both) .. ' ticks')
    WaitTicks(20)
    gate.row(silo:GetTacticalSiloAmmoCount() == 1 and not silo:IsUnitState('Busy'), 'and no third')

    -- Nothing in the magazine: it asks for one and waits.
    silo:RemoveTacticalSiloAmmo(1)
    local begun, shipped = 0, silo.OnSiloBuildStart
    silo.OnSiloBuildStart = function(self, w) begun = begun + 1 return shipped(self, w) end
    IssueTactical({ silo }, spot(x + 10 + side * (reach - 20), z + 10))
    WaitTicks(60)
    gate.row(begun == 1 and orders(silo) == 1 and silo:GetTacticalSiloAmmoCount() == 0,
        'an empty silo begins ' .. begun .. ' missile and keeps its ' .. orders(silo) .. ' order')
    silo:GiveTacticalSiloAmmo(1)
    for _ = 1, 400 do
        WaitTicks(1)
        if orders(silo) == 0 then break end
    end
    gate.row(silo:GetTacticalSiloAmmoCount() == 0 and orders(silo) == 0, 'and launches when it has one')

    silo:GiveTacticalSiloAmmo(2)
    silo:SetStunned(3)
    IssueTactical({ silo }, spot(x + 10 + side * (reach - 20), z + 10))
    WaitTicks(25)
    local meanwhile = silo:GetTacticalSiloAmmoCount()
    for _ = 1, 400 do
        WaitTicks(1)
        if orders(silo) == 0 then break end
    end
    gate.row(meanwhile == 2 and silo:GetTacticalSiloAmmoCount() == 1 and orders(silo) == 0,
        'stunned it has ' .. meanwhile .. ' of 2, and afterwards ' .. silo:GetTacticalSiloAmmoCount() .. ' and ' .. orders(silo) .. ' orders')
    silo:Destroy()

    -- A submarine goes to where it reaches the target from.
    x, z = site(24, 120, true)
    local boat = place('ues0304', x + 12, z + 10)
    local launcher
    for i = 1, boat:GetWeaponCount() do
        if boat:GetWeapon(i):GetBlueprint().NukeWeapon then launcher = boat:GetWeapon(i) end
    end
    launcher:ChangeMinRadius(5)
    launcher:ChangeMaxRadius(60)
    local told, hears = 0, boat.OnNukeLaunched
    boat.OnNukeLaunched = function(self) told = told + 1 return hears(self) end
    WaitTicks(20)
    boat:GiveNukeSiloAmmo(1)
    IssueNuke({ boat }, spot(x + 12, z + 110))
    local from
    for _ = 1, 900 do
        WaitTicks(1)
        if boat:GetNukeSiloAmmoCount() == 0 then
            local p = boat:GetPosition()
            from = VDist2(p[1], p[3], x + 12, z + 110)
            break
        end
    end
    gate.row(from and from <= 61 and from > 50, 'a submarine that reaches 60 goes there from 100 away and launches at ' .. tostring(from))
    gate.row(told == 1, 'OnNukeLaunched ran ' .. told .. ' times')
    for _ = 1, 200 do
        if orders(boat) == 0 then break end
        WaitTicks(1)
    end
    gate.row(orders(boat) == 0, 'and the order is over')

    -- One more is finished just as the other leaves, in a boat that vanilla's
    -- script has Busy for less than a tick.
    boat:Destroy()
    boat = place('uas0304', x + 12, z + 10)
    WaitTicks(20)
    boat:GiveNukeSiloAmmo(1)
    local spent, shipped = 0, boat.RemoveNukeSiloAmmo
    boat.RemoveNukeSiloAmmo = function(self, count)
        spent = spent + 1
        shipped(self, count)
        self:GiveNukeSiloAmmo(1)
    end
    IssueNuke({ boat }, spot(x + 12, z + 110))
    for _ = 1, 400 do
        WaitTicks(1)
        if spent > 0 and orders(boat) == 0 then break end
    end
    gate.row(spent == 1 and boat:GetNukeSiloAmmoCount() == 1 and orders(boat) == 0,
        'with one finished meanwhile: ' .. spent .. ' launched, ' .. orders(boat) .. ' orders')
    gate.done()
end)
