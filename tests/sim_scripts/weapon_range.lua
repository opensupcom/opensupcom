-- A weapon's range is a ring in the plane. The height between shooter and target costs no
-- range; MaxHeightDiff alone limits it.
gate.want = 3
gate.ticks = 2000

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
local function apart(a, b)
    local p, q = a:GetPosition(), b:GetPosition()
    return VDist2(p[1], p[3], q[1], q[3]), math.abs(p[2] - q[2]), VDist3(p, q)
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- A gun fires at what its army knows of, and this is beyond its sight.
    place('ueb3101', 'ARMY_1', 10, 50)
    local gun = place('ueb2104', 'ARMY_1', 10, 30)
    local reach = gun:GetWeapon(1):GetBlueprint().MaxRadius
    local flyer = place('uea0107', 'ARMY_2', 10 + reach - 0.3, 30)
    flyer:SetFireState(1)
    flyer:SetCanTakeDamage(false)
    -- An idle aircraft lands; one that is sent back to its place does not.
    local stay = flyer:GetPosition()
    local spot = { stay[1], stay[2], stay[3] }
    ForkThread(function()
        while not flyer:BeenDestroyed() do
            IssueClearCommands({ flyer })
            IssueMove({ flyer }, spot)
            WaitTicks(10)
        end
    end)
    WaitTicks(5)
    local flat, height, slant = apart(gun, flyer)
    gate.row(flat < reach and reach < slant,
        'an aircraft ' .. flat .. ' away and ' .. height .. ' up is ' .. slant .. ' away through the air, the gun reaches ' .. reach)
    local weapon, fired = gun:GetWeapon(1), 0
    local shipped = weapon.OnWeaponFired
    weapon.OnWeaponFired = function(self) fired = fired + 1 return shipped(self) end
    local function aims()
        local count = 0
        fired = 0
        for _ = 1, 20 do
            WaitTicks(2)
            if gun:GetWeapon(1):GetCurrentTarget() == flyer then count = count + 1 end
        end
        return count
    end
    local count = aims()
    gate.row(count > 0 and fired > 0, 'the gun aims at it ' .. count .. ' times and fires ' .. fired)
    -- Too high is too far: the gun follows it as it does what is just out of
    -- range (exe 0x005de846), and does not fire.
    weapon:ChangeMaxHeightDiff(height / 2)
    WaitTicks(2)
    aims()
    gate.row(fired == 0, 'with half that height as its limit it fires ' .. fired)
    gate.done()
end)
