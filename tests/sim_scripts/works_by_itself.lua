-- What begins without an order. A silo whose blueprint says AI.InitialAutoMode builds its
-- missiles by itself; an engineering station helps whatever is in its reach; a drone hangs on
-- whoever made it, helps there, comes back, and does not outlive its maker.
gate.want = 17
gate.ticks = 6000

local CX, CZ = 512, 512
local ground

local function clear()
    for _, u in GetUnitsInRect(Rect(CX - 100, CZ - 100, CX + 100, CZ + 100)) or {} do
        if not u:BeenDestroyed() then u:Destroy() end
    end
    WaitTicks(3)
end

local function make(id, dx, dz, army)
    return CreateUnitHPR(id, army or 'ARMY_1', CX + (dx or 0), ground, CZ + (dz or 0), 0, 0, 0)
end

local function states_mode(id)
    local ai = __blueprints[id].AI
    return ai and ai.InitialAutoMode and true or false
end

-- It has a magazine that missiles are built for.
local function has_magazine(id)
    for _, w in __blueprints[id].Weapon or {} do
        if w.CountedProjectile and (w.MaxProjectileStorage or 0) > 0 then return true end
    end
    return false
end

-- The unit's state on every one of so many ticks: how often it had it.
local function ticks_in(unit, state, ticks)
    local n = 0
    for _ = 1, ticks do
        WaitTicks(1)
        if unit:BeenDestroyed() then break end
        if unit:IsUnitState(state) then n = n + 1 end
    end
    return n
end

local function drone_of(home)
    for _, u in GetUnitsInRect(Rect(CX - 30, CZ - 30, CX + 30, CZ + 30)) or {} do
        local maker = EntityCategoryContains(categories.POD, u) and gate.shown(u):GetCreator()
        if maker and maker:GetEntityId() == home:GetEntityId() then return u end
    end
end

local function gap(a, b)
    local p, q = a:GetPosition(), b:GetPosition()
    return VDist3(p, q)
end

ForkThread(function()
    WaitTicks(1)
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    for _, p in GetReclaimablesInRect(Rect(CX - 100, CZ - 100, CX + 100, CZ + 100)) or {} do p:Destroy() end
    FlattenMapRect(CX - 100, CZ - 100, 200, 200, 40)
    ground = 40
    for i = 1, 2 do
        ArmyBrains[i]:GiveStorage('Energy', 1e8)
        ArmyBrains[i]:GiveStorage('Mass', 1e8)
        ArmyBrains[i]:GiveResource('Energy', 1e8)
        ArmyBrains[i]:GiveResource('Mass', 1e8)
    end

    -- The mode is what the blueprint says, and a silo in it begins of itself.
    local modes, begun, idle = true, 0, 0
    for _, id in { 'ueb4302', 'uab4302', 'urb4302', 'xsb4302', 'ueb2108', 'xsb2401', 'uel0111', 'ueb1101' } do
        local u = make(id)
        WaitTicks(12)
        modes = modes and gate.shown(u):IsAutoMode() == states_mode(id)
        local builds = u:IsUnitState('SiloBuildingAmmo')
        if builds ~= (states_mode(id) and has_magazine(id)) then modes = false end
        if builds then begun = begun + 1 else idle = idle + 1 end
        clear()
    end
    gate.row(modes and begun > 0 and idle > 0, 'a unit begins in the mode that its blueprint states')

    -- A commander whose launcher is not bought has a weapon that is switched off.
    local commander = make('uel0001')
    commander:SetAutoMode(true)
    WaitTicks(12)
    gate.row(not commander:IsUnitState('SiloBuildingAmmo'), 'no missile for a launcher that is off')
    clear()

    -- A station mends what is in its reach, and only while it may.
    local function mends(away, before)
        local station = make('xrb0104')
        if before then before(station) end
        WaitTicks(5)
        local tank = make('uel0303', away)
        tank:SetHealth(tank, 500)
        tank:SetRegenRate(0)
        WaitTicks(60)
        local more = tank:GetHealth() > 510
        clear()
        return more
    end
    local reach = __blueprints['xrb0104'].AI.GuardScanRadius
    gate.row(mends(reach - 5), 'a station mends a tank in its reach')
    gate.row(not mends(reach + 5), 'and none beyond it')
    gate.row(not mends(reach - 5, function(s) s:SetAutoMode(false) end), 'nor with auto mode off')
    gate.row(not mends(reach - 5, function(s) s:SetScriptBit('RULEUTC_ProductionToggle', true) end),
        'nor when it is switched off')

    -- Drones: of a station, and of a commander.
    for _, id in { 'xeb0104', 'uel0001' } do
        local home = make(id)
        WaitTicks(15)
        if id == 'uel0001' then home:CreateEnhancement('LeftPod') end
        WaitTicks(60)
        local drone = drone_of(home)
        local hung = drone and drone:IsUnitState('Attached') and gap(drone, home) < 4
        gate.row(hung, id .. ': its drone hangs on it while there is nothing to do')
        if not drone then break end

        local tank = make('uel0303', 9)
        tank:SetHealth(tank, 500)
        tank:SetRegenRate(0)
        if id == 'uel0001' then
            gate.row(ticks_in(drone, 'Repairing', 40) == 0, id .. ': its drone leaves the tank alone while its commander does')
            IssueRepair({ home }, tank)
        end
        gate.row(ticks_in(drone, 'Repairing', 100) > 20, id .. ': and flies out to help')
        tank:Destroy()
        IssueClearCommands({ home })
        WaitTicks(80)
        gate.row(drone:IsUnitState('Attached') and gap(drone, home) < 4, id .. ': and is back afterwards')

        IssueClearCommands({ drone })
        IssueMove({ drone }, { CX + 25, ground, CZ })
        WaitTicks(70)
        gate.row(not drone:IsUnitState('Attached') and gap(drone, home) > 10, id .. ': an order comes first')

        home:Kill()
        WaitTicks(30)
        gate.row(drone:BeenDestroyed() or drone:IsDead(), id .. ': its drone goes with it')
        clear()
    end
    gate.done()
end)
