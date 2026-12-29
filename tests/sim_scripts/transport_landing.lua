-- A transport comes down to its hover height in the middle of those it fetches, a beam lifts
-- each onto a bone of its own, and at the other end each falls from that bone.
gate.want = 20
gate.ticks = 6000

-- Level dry ground.
local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
-- Open water, deep enough to drown in.
local function sea(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    if GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) < 5 then good = false break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no water')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(72)
    WaitTicks(20)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local p = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function above(unit)
        local p = unit:GetPosition()
        return p[2] - GetSurfaceHeight(p[1], p[3])
    end
    local function all(units, test)
        for _, u in units do if not test(u) then return false end end
        return true
    end
    -- The two that are closest to each other on the ground.
    local function closest(units)
        local best = 1e9
        for i, a in units do
            for j, b in units do
                if i < j then
                    local p, q = a:GetPosition(), b:GetPosition()
                    best = math.min(best, VDist2(p[1], p[3], q[1], q[3]))
                end
            end
        end
        return best
    end
    -- How often the engine told a script, and in what order.
    local log = {}
    local function hear(unit, name, as)
        local before = unit[name]
        unit[name] = function(self, a, b, c)
            table.insert(log, as)
            if before then return before(self, a, b, c) end
        end
    end
    local function heard(as)
        local n, first, last = 0, nil, nil
        for i, l in log do if l == as then n = n + 1 first = first or i last = i end end
        return n, first or 0, last or 0
    end

    -- Loading: six small ones, two of them a good walk away.
    local plane = place('uea0107', 10, 10)
    local hover = plane:GetBlueprint().Air.TransportHoverHeight
    local cruise = plane:GetBlueprint().Physics.Elevation
    local tanks = {}
    for i, at in { { 30, 30 }, { 34, 30 }, { 30, 34 }, { 34, 34 }, { 44, 26 }, { 22, 40 } } do
        tanks[i] = place('uel0201', at[1], at[2])
        hear(tanks[i], 'OnStartTransportBeamUp', 'beam')
        hear(tanks[i], 'OnStopTransportBeamUp', 'beamed')
    end
    for name, as in { OnStartTransportLoading = 'start', OnTransportOrdered = 'ordered', OnTransportAttach = 'attach',
                      OnStopTransportLoading = 'stop', OnTransportAborted = 'aborted', OnTransportDetach = 'detach' } do
        hear(plane, name, as)
    end
    IssueMove({ plane }, spot(10, 68))
    WaitTicks(30)
    local from = above(plane)
    IssueClearCommands({ plane })
    IssueTransportLoad(tanks, plane)
    WaitTicks(2)
    gate.row(table.getn(plane:GetCommandQueue()) > 0 and plane:IsUnitState('TransportLoading'),
        'the transport gets the order as well as those who board it')
    local first, lowest, highest, layer = nil, 1e9, 0, nil
    local took = within(1200, function()
        if tanks[1]:IsUnitState('Attached') or tanks[2]:IsUnitState('Attached') or tanks[3]:IsUnitState('Attached') then
            layer = layer or plane:GetCurrentLayer()
            lowest, highest = math.min(lowest, above(plane)), math.max(highest, above(plane))
        end
        return all(tanks, function(u) return u:IsUnitState('Attached') end)
    end)
    gate.row(took, 'six tanks aboard after ' .. tostring(took) .. ' ticks')
    gate.row(from > cruise * 0.8 and lowest > hover * 0.5 and highest < hover + 1.5,
        string.format('it came down from %.1f to between %.1f and %.1f; it hovers at %.1f', from, lowest, highest, hover))
    gate.row(layer == 'Land', 'down it is on the layer Land: ' .. tostring(layer))
    local p = plane:GetPosition()
    gate.row(VDist2(p[1], p[3], x + 32.3, z + 32.3) < 8, string.format('it came to the middle of them: %.1f away', VDist2(p[1], p[3], x + 32.3, z + 32.3)))
    WaitTicks(3)
    local starts, s1 = heard('start')
    local orders, o1 = heard('ordered')
    local attached, a1, a2 = heard('attach')
    local stops, e1 = heard('stop')
    gate.row(starts == 1 and orders == 1 and attached == 6 and stops == 1 and s1 < o1 and o1 < a1 and a2 < e1,
        string.format('its script hears: start %d at %d, ordered %d at %d, attach %d from %d to %d, stop %d at %d', starts, s1, orders, o1, attached, a1, a2, stops, e1))
    gate.row(heard('beam') == 6 and heard('beamed') == 6 and heard('aborted') == 0,
        'and theirs of a beam: ' .. heard('beam') .. ' on, ' .. heard('beamed') .. ' off; aborted ' .. heard('aborted'))
    gate.row(not plane:IsUnitState('TransportLoading') and all(tanks, function(u) return not u:IsUnitState('TransportLoading') end),
        'nobody is loading any more')

    -- Hanging on it.
    local slot = {}
    for i, u in tanks do local q = u:GetPosition() slot[i] = { q[1] - p[1], q[2] - p[2], q[3] - p[3] } end
    local hung = closest(tanks)
    gate.row(hung > 0.3 and all(tanks, function(u) return above(u) < above(plane) + 0.5 end),
        string.format('each hangs on a bone of its own: the closest two are %.2f apart', closest(tanks)))
    IssueMove({ plane }, spot(50, 50))
    WaitTicks(40)
    gate.row(all(tanks, function(u) return u:GetCurrentLayer() == 'Air' end) and plane:GetCurrentLayer() == 'Air',
        'in the air they are on its layer: ' .. tanks[1]:GetCurrentLayer())
    gate.row(math.abs(closest(tanks) - hung) < 0.1 and all(tanks, function(u)
        local q, r = u:GetPosition(), plane:GetPosition()
        return VDist3(q, r) < 6
    end), string.format('and still with it, the closest two %.2f apart', closest(tanks)))

    -- Unloading.
    local target = spot(24, 56)
    IssueTransportUnload({ plane }, target)
    local let = within(1200, function() return tanks[1]:GetParent() == tanks[1] end)
    local height = above(plane)
    gate.row(let and height < hover + 1.5, string.format('it lets them go after %s ticks, %.1f above the ground', tostring(let), height))
    local down = within(60, function() return all(tanks, function(u) return u:GetCurrentLayer() == 'Land' end) end)
    WaitTicks(5)
    local worst = 0
    for _, u in tanks do worst = math.max(worst, math.abs(above(u))) end
    gate.row(down and worst < 0.2, string.format('all on the ground %s ticks later, at most %.2f off it', tostring(down), worst))
    gate.row(closest(tanks) > hung / 2 and all(tanks, function(u)
        local q = u:GetPosition()
        return VDist2(q[1], q[3], target[1], target[3]) < 12
    end), string.format('no two at one place: the closest are %.2f apart', closest(tanks)))
    gate.row(heard('detach') == 6 and not plane:IsUnitState('TransportUnloading') and table.getn(plane:GetCargo()) == 0,
        'and its script heard of each: ' .. heard('detach'))
    IssueMove(tanks, spot(40, 20))
    local up = 0
    local drove = within(400, function()
        up = math.max(up, above(plane))
        return all(tanks, function(u) local q = u:GetPosition() return VDist2(q[1], q[3], x + 40, z + 20) < 8 end)
    end)
    gate.row(drove and up > hover + 1, string.format('they drive off after %s ticks, and it was up again: %.1f', tostring(drove), up))

    -- A building is not a place to come down on.
    local hall = place('ueb0101', 56, 30)
    IssueTransportLoad({ tanks[1], tanks[2] }, plane)
    within(1200, function() return tanks[1]:IsUnitState('Attached') and tanks[2]:IsUnitState('Attached') end)
    IssueTransportUnload({ plane }, hall:GetPosition())
    within(1200, function() return tanks[1]:GetCurrentLayer() == 'Land' and tanks[1]:GetParent() == tanks[1] end)
    WaitTicks(20)
    local clear, size = true, hall:GetBlueprint().Footprint
    for i = 1, 2 do
        local q, h = tanks[i]:GetPosition(), hall:GetPosition()
        clear = clear and not tanks[i]:IsDead() and (math.abs(q[1] - h[1]) > size.SizeX / 2 or math.abs(q[3] - h[3]) > size.SizeZ / 2)
    end
    gate.row(clear, 'sent to unload onto a factory it comes down beside it')

    -- Over water it comes down as well: what floats floats, what does not is lost.
    -- (FAF's engine asks for the category CANLANDONWATER, which its scripts give
    -- to every transport.)
    local wx, wz = sea(40)
    wx, wz = wx + 20, wz + 20
    local ferry = place('uea0107', 20, 10)
    local drowns, floats = place('uel0201', 24, 14), place('uel0203', 16, 14)
    IssueTransportLoad({ drowns, floats }, ferry)
    IssueTransportUnload({ ferry }, { wx, GetSurfaceHeight(wx, wz), wz })
    local gone = within(2500, function() return table.getn(ferry:GetCargo()) == 0 and ferry:IsIdleState() end)
    WaitTicks(60)
    local at = floats:GetPosition()
    gate.row(gone and (drowns:BeenDestroyed() or drowns:IsDead()) and not floats:IsDead(),
        'over water after ' .. tostring(gone) .. ' ticks a tank is lost and a hovercraft is not')
    gate.row(not floats:IsDead() and VDist2(at[1], at[3], wx, wz) < 15 and math.abs(above(floats)) < 1 and floats:GetCurrentLayer() == 'Water',
        'it is on the water: ' .. floats:GetCurrentLayer())

    -- Shot down with its cargo.
    IssueTransportLoad(tanks, plane)
    within(1200, function() return all(tanks, function(u) return u:IsUnitState('Attached') end) end)
    IssueMove({ plane }, spot(36, 36))
    WaitTicks(60)
    plane:Kill()
    within(600, function() return plane:BeenDestroyed() end)
    WaitTicks(150)
    local lost, up = 0, 0
    for _, u in tanks do
        if u:BeenDestroyed() or u:IsDead() then lost = lost + 1 end
        if not u:BeenDestroyed() and above(u) > 1 then up = up + 1 end
    end
    gate.row(lost >= 5 and up == 0, lost .. ' of 6 die with a transport that is shot down, ' .. up .. ' stay in the air')
    gate.done()
end)
