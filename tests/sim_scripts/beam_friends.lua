-- A beam asks the script of everything in its way whether it may strike it, so it goes through
-- the shooter's own tanks and through the shield over its own head.
gate.want = 6
gate.ticks = 3000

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

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    for _, army in { 1, 2 } do
        ArmyBrains[army]:GiveStorage('Energy', 1000000)
        ArmyBrains[army]:GiveResource('Energy', 1000000)
    end
    local x, z = site(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function main_gun(unit)
        for i = 1, unit:GetWeaponCount() do
            local weapon = unit:GetWeapon(i)
            if weapon.Label == 'MainGun' then return weapon end
        end
    end
    -- What the beam of one shooter strikes, by army and by kind.
    local function watch(unit)
        local beam = main_gun(unit).Beams[1].Beam
        local seen = {}
        local shipped = beam.OnImpact
        beam.OnImpact = function(self, kind, what)
            local key = kind .. (what and what:GetArmy() or '')
            seen[key] = (seen[key] or 0) + 1
            return shipped(self, kind, what)
        end
        return seen
    end
    local function text(seen)
        local out = ''
        for key, n in seen do out = out .. ' ' .. key .. ' (' .. n .. ')' end
        return out == '' and ' nothing' or out
    end

    local dome = place('ueb4202', 'ARMY_1', 20, 36)
    WaitTicks(100)
    local shield = dome.MyShield
    local tank = place('uel0303', 'ARMY_1', 26, 30)
    local target = place('ueb1101', 'ARMY_2', 33, 30)
    target:SetMaxHealth(1000000)
    target:SetHealth(target, 1000000)
    local spider = place('url0402', 'ARMY_1', 18, 30)
    local seen = watch(spider)
    local tank_full, shield_full, target_full = tank:GetHealth(), shield:GetHealth(), target:GetHealth()
    tank:SetFireState(1)
    WaitTicks(120)
    gate.row(shield_full > 0 and shield:GetHealth() >= shield_full,
        'the shield over the shooter\'s head has ' .. shield:GetHealth() .. ' of ' .. shield_full)
    gate.row(tank:GetHealth() == tank_full, 'its own tank in the line of fire has ' .. tank:GetHealth() .. ' of ' .. tank_full)
    gate.row(not seen.Unit1 and not seen.Shield1, 'the beam struck' .. text(seen))
    gate.row((seen.Unit2 or 0) > 0 and target:GetHealth() < target_full,
        'and the enemy building behind it has ' .. target:GetHealth() .. ' of ' .. target_full)
    for _, unit in { dome, tank, target, spider } do unit:Destroy() end
    WaitTicks(5)

    -- An enemy's shield does stop it.
    dome = place('ueb4202', 'ARMY_2', 40, 30)
    WaitTicks(100)
    shield = dome.MyShield
    shield_full = shield:GetHealth()
    spider = place('url0402', 'ARMY_1', 18, 30)
    seen = watch(spider)
    WaitTicks(120)
    gate.row((seen.Shield2 or 0) > 0, 'against an enemy dome the beam struck' .. text(seen))
    gate.row(shield:BeenDestroyed() or shield:GetHealth() < shield_full, 'which has lost health')
    gate.done()
end)
