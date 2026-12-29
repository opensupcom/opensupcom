-- A true/false blueprint value may be a number: vanilla's nuclear submarine says `ManualFire =
-- 1`. Its missile must not count as the weapon that an attack order closes in for.
gate.want = 2
gate.ticks = 4000

local function site(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    good = GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) >= 5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(40, 320)
    local boat = place('ues0304', 'ARMY_1', x + 20, z + 10)
    local target = place('ueb3102', 'ARMY_2', x + 20, z + 310)
    target:SetCanTakeDamage(false)
    local other, manual = 0, 0
    for i = 1, boat:GetWeaponCount() do
        local bp = boat:GetWeapon(i):GetBlueprint()
        if bp.ManualFire then manual = math.max(manual, bp.MaxRadius)
        elseif bp.Damage > 0 and bp.TargetType ~= 'RULEWTT_Projectile' then other = math.max(other, bp.MaxRadius or 0) end
    end
    local function distance()
        local p, q = boat:GetPosition(), target:GetPosition()
        return VDist2(p[1], p[3], q[1], q[3])
    end
    local first = distance()
    gate.row(other > 0 and other < first and first < manual,
        'the target is ' .. first .. ' away, the boat\'s own weapons reach ' .. other .. ' and its nuke ' .. manual)
    IssueAttack({ boat }, target)
    for _ = 1, 300 do
        if distance() <= other then break end
        WaitTicks(10)
    end
    gate.row(distance() <= other, 'ordered to attack, the boat closes to ' .. distance())
    gate.done()
end)
