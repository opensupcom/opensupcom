-- A weapon without damage fires like any other; what it does is its script's business: FAF's
-- Chrono Dampener stuns, its Loyalist turns a missile round, and the Megalith launches its hack
-- pegs.
local faf = __blueprints['url0303'].Weapon[3].Label == 'RedirectMissile'
gate.want = faf and 6 or 1
gate.ticks = 4000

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
local x, z
local function place(bp, army, dx, dz)
    return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
end
local function count_fire(weapon)
    local seen = { n = 0, weapon = weapon }
    local shipped = weapon.CreateProjectileAtMuzzle
    weapon.CreateProjectileAtMuzzle = function(self, muzzle)
        seen.n = seen.n + 1
        return shipped(self, muzzle)
    end
    return seen
end

ForkThread(function()
    WaitTicks(1)
    x, z = site(60)
    local megalith = place('xrl0403', 'ARMY_1', 10, 30)
    local pegs
    for i = 1, megalith:GetWeaponCount() do
        local weapon = megalith:GetWeapon(i)
        if weapon.Label == 'HackPegLauncher' then
            pegs = count_fire(weapon)
        else
            weapon:SetEnabled(false)
        end
    end
    local target = place('ueb1101', 'ARMY_2', 30, 30)
    target:SetCanTakeDamage(false)
    WaitTicks(20)
    -- Its script keeps the launcher off until a campaign map switches it on.
    -- What the pegs do once they have landed is not asked here.
    local launch = pegs.weapon.CreateProjectileAtMuzzle
    pegs.weapon.CreateProjectileAtMuzzle = function(self, muzzle)
        launch(self, muzzle):Destroy()
    end
    megalith:SetWeaponEnabledByLabel('HackPegLauncher', true)
    WaitTicks(150)
    gate.row(pegs.n > 0, 'a Megalith fires its hack pegs ' .. pegs.n .. ' times')
    megalith:Destroy()
    target:Destroy()
    if not faf then gate.done() return end

    local acu = place('ual0001', 'ARMY_1', 20, 30)
    local tank = place('uel0201', 'ARMY_2', 32, 30)
    tank:SetFireState(1)
    tank:SetCanTakeDamage(false)
    WaitTicks(60)
    gate.row(not tank:IsStunned(), 'a tank near a commander without the Chrono Dampener is not stunned')
    acu:CreateEnhancement('ChronoDampener')
    local stunned, last, turns = 0, false, 0
    for _ = 1, 150 do
        WaitTicks(2)
        local now = tank:IsStunned()
        if now then stunned = stunned + 1 end
        if now and not last then turns = turns + 1 end
        last = now
    end
    gate.row(stunned > 0 and stunned < 150, 'with it, it is for ' .. stunned .. ' of 150 ticks')
    gate.row(turns > 1, 'in ' .. turns .. ' waves')
    acu:Destroy()
    tank:Destroy()

    -- A missile that comes down beside a Loyalist, inside its ring and low.
    for _, thing in GetReclaimablesInRect(Rect(x - 30, z - 10, x + 70, z + 70)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    local loyalist = place('url0303', 'ARMY_1', 40, 30)
    local redirect
    for i = 1, loyalist:GetWeaponCount() do
        local weapon = loyalist:GetWeapon(i)
        if weapon.Label == 'RedirectMissile' then redirect = count_fire(weapon) else weapon:SetEnabled(false) end
    end
    local silo = place('ueb1101', 'ARMY_1', 40, 39)
    local launcher = place('ueb2108', 'ARMY_2', -10, 30)
    launcher:SetCanTakeDamage(false)
    launcher:GiveTacticalSiloAmmo(1)
    WaitTicks(10)
    local full = silo:GetHealth()
    IssueTactical({ launcher }, silo)
    WaitTicks(300)
    gate.row(redirect.n > 0, 'a Loyalist answers a tactical missile ' .. redirect.n .. ' times')
    gate.row(not silo:BeenDestroyed() and silo:GetHealth() == full,
        'and the building it was meant for has ' .. (silo:BeenDestroyed() and 0 or silo:GetHealth()) .. ' of ' .. full .. ' health left')
    gate.done()
end)
