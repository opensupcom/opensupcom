-- Whoever carries it, a unit heals (exe 0x006afb86): in a transport's clamps as fast as on the
-- ground, and up to full health.
gate.want = 3
gate.ticks = 6000

-- Level ground, `size` across.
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

ForkThread(function()
    WaitTicks(1)
    local x, z = site(40)
    WaitTicks(20)
    local function place(bp, x, z)
        return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function aboard(u) return u:IsUnitState('Attached') end

    local bus, tank, grounded = place('uea0107', x + 20, z + 20), place('uel0201', x + 17, z + 30), place('uel0201', x + 5, z + 5)
    WaitTicks(3)
    IssueTransportLoad({ tank }, bus)
    local tick = within(1500, function() return aboard(tank) end)
    gate.row(tick, 'a tank aboard after ' .. tostring(tick) .. ' ticks')

    -- What each gets back in twenty ticks, at five a second.
    local gained = {}
    for i, unit in { grounded, tank } do
        unit:SetRegenRate(5)
        unit:SetHealth(unit, unit:GetMaxHealth() - 50)
        gained[i] = unit:GetHealth()
    end
    WaitTicks(20)
    for i, unit in { grounded, tank } do gained[i] = unit:GetHealth() - gained[i] end
    gate.row(gained[1] > 0 and aboard(tank) and math.abs(gained[2] - gained[1]) < 0.1,
        'on the ground it gets ' .. gained[1] .. ' back, in the clamps ' .. gained[2])
    WaitTicks(200)
    gate.row(tank:GetHealth() == tank:GetMaxHealth(), 'the tank has ' .. tank:GetHealth() .. ' of ' .. tank:GetMaxHealth())
    gate.done()
end)
