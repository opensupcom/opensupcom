-- Something that drives or flies past is hit as often whether it is older than the gun or
-- younger. In the original nothing has moved when a shot leaves. In ours a unit moves when its
-- turn comes, so a target that is older than the gun has moved already in the tick the gun
-- fires in, and one that is younger has not. Whoever changes when a shot is made has to lead
-- both alike.
gate.want = 6
gate.ticks = 6000

local function site(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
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
    SetAlliance(1, 2, 'Enemy')
    SetAlliance(2, 1, 'Enemy')
    local x, z = site(80, 40)
    for _, prop in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 90, z + 50)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    local function place(bp, army, dx, dz)
        local unit = CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        unit:SetCanBeKilled(false)
        unit:SetMaxHealth(1e6)
        unit:SetHealth(nil, 1e6)
        return unit
    end

    for gun, prey in { uel0201 = 'uel0101', uel0104 = 'uea0102' } do
        local share = {}
        for _, older in { true, false } do
            local shots, hits, target = 0, 0
            local function come()
                target = place(prey, 'ARMY_2', 10, 18)
                target:SetFireState(1)
                for k = 1, target:GetWeaponCount() do target:GetWeapon(k):SetEnabled(false) end
            end
            if older then come() end
            local guns = {}
            for i = 1, 6 do guns[i] = place(gun, 'ARMY_1', 20 + 6 * i, 4) end
            if not older then come() end
            for _, unit in guns do
                for k = 1, unit:GetWeaponCount() do
                    local weapon = unit:GetWeapon(k)
                    local make = weapon.CreateProjectileAtMuzzle
                    if make then
                        weapon.CreateProjectileAtMuzzle = function(self, muzzle)
                            local shell = make(self, muzzle)
                            if shell and not IsDestroyed(shell) then
                                shots = shots + 1
                                local shipped = shell.OnImpact
                                shell.OnImpact = function(it, kind, other)
                                    if other == target and not it.Counted then it.Counted = true hits = hits + 1 end
                                    return shipped(it, kind, other)
                                end
                            end
                            return shell
                        end
                    end
                end
            end
            for _ = 1, 8 do
                IssueMove({ target }, Vector(x + 74, 0, z + 18))
                IssueMove({ target }, Vector(x + 10, 0, z + 18))
            end
            WaitTicks(900)
            share[older] = hits / math.max(1, shots)
            gate.row(shots > 60 and share[older] > 0.5, gun .. ' at ' .. prey .. ', which is ' .. (older and 'older' or 'younger') .. ': '
                .. hits .. ' of ' .. shots .. ' shots hit')
            target:Destroy()
            for _, unit in guns do unit:Destroy() end
            WaitTicks(10)
        end
        gate.row(math.abs(share[true] - share[false]) < 0.15, gun .. ' at ' .. prey .. ': that is much the same')
    end
    gate.done()
end)
