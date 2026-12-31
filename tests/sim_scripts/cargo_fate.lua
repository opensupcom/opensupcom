-- What becomes of cargo. A transport or carrier that is killed takes it along there and then
-- (Unit::Kill, exe 0x006aee75). One that is destroyed without being killed, by a script or by a
-- reclaimer, lets it go when it goes itself, and its script hears of each (Unit::OnDestroy,
-- Moho 0x10287f80). What is stored in a carrier has nowhere to go and is destroyed either way
-- (exe 0x005edeb0).
gate.want = 17
gate.ticks = 9000

-- Level ground, or open water, `size` across.
local function site(size, wet)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    local deep = GetSurfaceHeight(x + dx, z + dz) - ground
                    if wet then good = deep > 5
                    else good = deep == 0 and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(100)
    local wx, wz = site(60, true)
    WaitTicks(20)
    local function put(bp, px, pz)
        return CreateUnitHPR(bp, 'ARMY_1', px, GetSurfaceHeight(px, pz), pz, 0, 0, 0)
    end
    local function place(bp, dx, dz) return put(bp, x + dx, z + dz) end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function count(units, test)
        local n = 0
        for _, u in units do if test(u) then n = n + 1 end end
        return n
    end
    local function gone(u) return u:BeenDestroyed() end
    local function aboard(u) return u:IsUnitState('Attached') end
    -- How often each of these was called.
    local function hear(units, name)
        local calls = { n = 0 }
        for _, u in units do
            local shipped = u[name]
            u[name] = function(self, a, b, c)
                calls.n = calls.n + 1
                if shipped then return shipped(self, a, b, c) end
            end
        end
        return calls
    end
    local faf = put('uel0201', x + 95, z + 95).Blueprint ~= nil

    -- Stored aircraft. FAF's scripts kill them themselves, before the engine looks.
    local function carrier(bp, px, pz, n)
        local ship, planes = put(bp, px, pz), {}
        for i = 1, n do planes[i] = put('uaa0102', px + 3 * i, pz + 6) end
        WaitTicks(3)
        for _, p in planes do ship:AddUnitToStorage(p) end
        WaitTicks(5)
        return ship, planes, hear(planes, 'DestroyedOnTransport'), hear(planes, 'OnKilled')
    end
    for _, c in { { 'uas0303', wx + 15, wz + 15, 'ship' }, { 'uaa0310', x + 70, z + 70, 'CZAR' } } do
        local ship, planes, told, killed = carrier(c[1], c[2], c[3], 3)
        gate.row(table.getn(ship:GetCargo()) == 3 and count(planes, aboard) == 3, 'three aircraft in the ' .. c[4])
        ship:Kill()
        WaitTicks(1)
        gate.row(count(planes, gone) == 3 and not ship:BeenDestroyed(),
            'it is killed: ' .. count(planes, gone) .. ' of 3 are gone a tick later, and it is still sinking or falling')
        gate.row(told.n == (faf and 0 or 3) and killed.n == (faf and 3 or 0),
            'they are not killed by the engine but destroyed: told ' .. told.n .. ', killed ' .. killed.n)
    end
    local ship, planes, told, killed = carrier('uas0303', wx + 45, wz + 45, 2)
    ship:Destroy()
    gate.row(count(planes, gone) == 0 and count(planes, aboard) == 2, 'a carrier that a script destroys has its aircraft until the tick is over')
    WaitTicks(1)
    gate.row(count(planes, gone) == 2 and told.n == 2 and killed.n == 0,
        'then ' .. count(planes, gone) .. ' of 2 go with it: told ' .. told.n .. ', killed ' .. killed.n)

    -- Loaded transports.
    local function loaded(dx, dz)
        local bus, tanks = place('uea0107', dx, dz), {}
        for i = 1, 2 do tanks[i] = place('uel0201', dx + 4 * i, dz + 6) end
        WaitTicks(3)
        IssueTransportLoad(tanks, bus)
        return bus, tanks
    end
    local function fate(tanks, what)
        if faf then
            -- Unit.OnDetachedFromTransportThread finds the transport destroyed.
            local tick = within(10, function() return count(tanks, gone) == 2 end)
            gate.row(tick, what .. ' in FAF it goes too: ' .. tostring(tick) .. ' ticks')
        else
            within(100, function() return count(tanks, function(u) return u:GetCurrentLayer() == 'Land' end) == 2 end)
            local free = count(tanks, function(u)
                return not u:BeenDestroyed() and not u:IsDead() and not aboard(u) and u:GetCurrentLayer() == 'Land'
                    and not u:GetWeapon(1):GetOnTransport()
            end)
            gate.row(free == 2, what .. ' in vanilla it falls and can shoot again: ' .. free .. ' of 2')
        end
    end
    -- Made first, so they have their turn in a tick before the cargo has.
    local workers = {}
    for i = 1, 4 do
        workers[i] = place('uel0105', 4 + 4 * i, 58)
        workers[i]:SetBuildRate(500)
    end
    local bus, tanks = loaded(10, 10)
    local other, others = loaded(10, 50)
    local all = within(1500, function() return count(tanks, aboard) == 2 and count(others, aboard) == 2 end)
    gate.row(all, 'two transports with two tanks each after ' .. tostring(all) .. ' ticks')
    local heard = hear({ bus }, 'OnTransportDetach')
    bus:Destroy()
    WaitTicks(1)
    gate.row(gone(bus) and heard.n == 2 and count(tanks, aboard) == 0,
        'one is destroyed by a script, and hears of ' .. heard.n .. ' of 2 that get off')
    fate(tanks, 'its cargo:')

    -- What flies is not reclaimed; it hovers just above the ground, on the layer Land.
    heard = hear({ other }, 'OnTransportDetach')
    local down = within(900, function() return other:GetCurrentLayer() == 'Land' end)
    IssueReclaim(workers, other)
    local took = within(3000, function() return gone(other) end)
    WaitTicks(1) -- it lets go of them when it goes, at the end of that tick
    gate.row(took and heard.n == 2,
        'the other is down after ' .. tostring(down) .. ' ticks, reclaimed after ' .. tostring(took) .. ', and hears of ' .. heard.n)
    fate(others, 'its cargo:')

    -- Aircraft on a pad. FAF's lets them go before it dies.
    local pad = place('ueb5202', 60, 20)
    local scouts = { place('uea0101', 50, 30), place('uea0101', 70, 30) }
    WaitTicks(5)
    for _, s in scouts do
        s:SetFuelRatio(0.5) -- enough to get there
        s:SetHealth(s, 1)
        gate.order({ s }, 'Dock', 0, 0, pad)
    end
    local docked = within(900, function() return count(scouts, aboard) == 2 end)
    gate.row(docked, 'two aircraft on a pad after ' .. tostring(docked) .. ' ticks')
    killed = hear(scouts, 'OnKilled')
    pad:Kill()
    gate.row(count(scouts, aboard) == 0, 'none is on it any more when it has been killed')
    if faf then
        gate.row(killed.n == 0 and count(scouts, function(u) return not u:IsDead() end) == 2, 'in FAF both live')
    else
        gate.row(killed.n > 0, 'in vanilla they die with it, 99 of 100: ' .. killed.n .. ' of 2')
    end
    WaitTicks(300)
    local left = count(scouts, function(u) return not gone(u) and u:IsDead() end)
    gate.row(left == 0, 'and a dead one does not stay in the air: ' .. left)
    gate.done()
end)
