-- One that is killed aboard a transport is let go first (Unit::Kill, exe 0x006aed1b): the
-- transport hears OnTransportDetach, and it falls. Over ground on which it cannot stand it
-- stays aboard, and the transport hears OnAttachedKilled. Either way it is overkilled tenfold
-- (0x006aed4a) and leaves no wreck.
gate.want = 8
gate.ticks = 6000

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
    local x, z = site(40)
    local wx, wz = site(40, true)
    WaitTicks(20)
    for _, prop in GetReclaimablesInRect(Rect(x, z, x + 40, z + 40)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function aboard(u) return u:IsUnitState('Attached') end

    local bus, tanks = place('uea0107', 20, 20), {}
    for i = 1, 2 do tanks[i] = place('uel0201', 12 + 5 * i, 30) end
    WaitTicks(3)
    IssueTransportLoad(tanks, bus)
    local tick = within(1500, function() return aboard(tanks[1]) and aboard(tanks[2]) end)
    gate.row(tick, 'two tanks aboard after ' .. tostring(tick) .. ' ticks')

    -- What the scripts hear, in order.
    local heard, ratio, hung = '', nil, nil
    local function hear(unit, name)
        local shipped = unit[name]
        unit[name] = function(self, a, b, c)
            heard = heard .. name .. ' '
            if name == 'OnKilled' then ratio, hung = c, aboard(self) end
            if shipped then return shipped(self, a, b, c) end
        end
    end
    hear(bus, 'OnTransportDetach')
    hear(bus, 'OnAttachedKilled')
    for _, tank in tanks do hear(tank, 'OnKilled') end

    local at = { unpack(tanks[1]:GetPosition()) }
    local height = at[2] - GetSurfaceHeight(at[1], at[3])
    local function props()
        local n = 0
        for _, prop in GetReclaimablesInRect(Rect(at[1] - 10, at[3] - 10, at[1] + 10, at[3] + 10)) or {} do
            if IsProp(prop) then n = n + 1 end
        end
        return n
    end
    local there = props()
    tanks[1]:Kill()
    gate.row(heard == 'OnTransportDetach OnKilled ', 'one is killed, and the scripts hear: ' .. heard)
    gate.row(hung == false and ratio == 10, 'it hangs there no longer, killed ' .. tostring(ratio) .. ' times over')
    gate.row(aboard(tanks[2]) and not bus:IsDead(), 'the other one does')
    local down = within(300, function()
        if tanks[1]:BeenDestroyed() then return true end
        local p = tanks[1]:GetPosition()
        return p[2] - GetSurfaceHeight(p[1], p[3]) < 0.5
    end)
    gate.row(height > 1 and down, 'it falls ' .. height .. ' in ' .. tostring(down) .. ' ticks')
    within(600, function() return tanks[1]:BeenDestroyed() end)
    WaitTicks(5)
    local wrecks = props() - there
    gate.row(tanks[1]:BeenDestroyed() and wrecks == 0, 'and leaves no wreck: ' .. wrecks)

    IssueMove({ bus }, { wx + 20, 0, wz + 20 })
    tick = within(3000, function() return VDist2(bus:GetPosition()[1], bus:GetPosition()[3], wx + 20, wz + 20) < 6 end)
    heard, ratio, hung = '', nil, nil
    tanks[2]:Kill()
    gate.row(tick and heard == 'OnAttachedKilled OnKilled ', 'over water, after ' .. tostring(tick) .. ' ticks, they hear: ' .. heard)
    gate.row(ratio == 10, 'killed ' .. tostring(ratio) .. ' times over as well')
    gate.done()
end)
