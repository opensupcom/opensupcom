-- Only the turret reckons where a shell has to go. In the original the shell then leaves the way the
-- turret has found, and where no arc reaches the target nothing is fired (exe 0x00637aae). A gun that
-- reckons anew when the shell leaves shoots flat over the ground at a tank that drives out of its reach.
gate.want = 7
gate.ticks = 4000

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

local function angle(x, y, z, u, v, w)
    local dot = (x * u + y * v + z * w) / math.sqrt((x * x + y * y + z * z) * (u * u + v * v + w * w))
    return math.deg(math.acos(math.min(1, dot)))
end

ForkThread(function()
    WaitTicks(1)
    SetAlliance(1, 2, 'Enemy')
    SetAlliance(2, 1, 'Enemy')
    local x, z = site(48, 84)
    for _, prop in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 58, z + 94)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    local function place(id, army, dx, dz)
        local unit = CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        unit:SetCanBeKilled(false)
        unit:SetMaxHealth(1e6)
        unit:SetHealth(nil, 1e6)
        for k = 1, unit:GetWeaponCount() do if army == 'ARMY_2' then unit:GetWeapon(k):SetEnabled(false) end end
        return unit
    end

    -- All shells of these guns: how steep they start, and how far from the way the barrel points.
    local function watch(guns)
        local seen = { shells = 0, flat = 0, off = 0, there = 0 }
        for _, unit in guns do
            local gun = unit:GetWeapon(1)
            gun:SetFiringRandomness(0)
            local make = gun.CreateProjectile
            gun.CreateProjectile = function(self, muzzle)
                local bx, by, bz = self.unit:GetBoneDirection(muzzle)
                local shell = make(self, muzzle)
                if not shell or IsDestroyed(shell) then return shell end
                local vx, vy, vz = shell:GetVelocity()
                seen.shells = seen.shells + 1
                if vy < math.sqrt(vx * vx + vz * vz) * 0.8 then seen.flat = seen.flat + 1 end
                seen.off = math.max(seen.off, angle(vx, vy, vz, bx, by, bz))
                local at, to = self.unit:GetPosition(), seen.target:GetPosition()
                seen.from = math.sqrt((at[1] - to[1]) * (at[1] - to[1]) + (at[3] - to[3]) * (at[3] - to[3]))
                local shipped = shell.OnImpact
                shell.OnImpact = function(it, kind, other)
                    if VDist3(it:GetPosition(), seen.target:GetPosition()) < 5 then seen.there = seen.there + 1 end
                    return shipped(it, kind, other)
                end
                return shell
            end
        end
        return seen
    end

    -- A tank that drives to and fro through the end of their reach.
    gate.watch(x + 24, z + 35, 60)
    local bp = __blueprints.uel0103.Weapon[1]
    local guns = {}
    for i = 1, 6 do guns[i] = place('uel0103', 'ARMY_1', 4 + 6 * i, 6) end
    local seen = watch(guns)
    seen.target = place('uel0201', 'ARMY_2', 24, 24)
    for _ = 1, 6 do
        IssueMove({ seen.target }, Vector(x + 24, 0, z + 50))
        IssueMove({ seen.target }, Vector(x + 24, 0, z + 20))
    end
    WaitTicks(1500)
    gate.row(bp.BallisticArc == 'RULEUBA_HighArc' and seen.shells > 40, 'guns with a high arc fire ' .. seen.shells .. ' shells at a tank that drives off and comes back')
    gate.row(seen.flat == 0, 'none of them starts flat: ' .. seen.flat)
    gate.row(seen.off < bp.FiringTolerance + 1, 'each leaves the way its barrel points, within what is on target for it: '
        .. string.format('%.2f degrees at most, and the tolerance is %s', seen.off, tostring(bp.FiringTolerance)))
    for _, unit in guns do unit:Destroy() end
    seen.target:Destroy()
    WaitTicks(60)

    -- What is in range but further off than any arc of the shell's speed goes.
    local reach = bp.MuzzleVelocity * bp.MuzzleVelocity / 4.9
    local gun = place('uel0103', 'ARMY_1', 24, 4)
    gun:GetWeapon(1):ChangeMaxRadius(reach * 1.5)
    seen = watch({ gun })
    seen.target = place('ueb0101', 'ARMY_2', 24, 4 + reach * 1.25)
    WaitTicks(150)
    gate.row(gun:GetWeapon(1):GetCurrentTarget() == seen.target, 'a gun has a target that is in range')
    gate.row(seen.shells == 0, 'and fires nothing at it, for no arc gets there: ' .. seen.shells .. ' shells')
    -- Whether a unit under an order to attack is close enough goes by the range alone (0x005ddaf0).
    local stood = { unpack(gun:GetPosition()) }
    IssueAttack({ gun }, seen.target)
    WaitTicks(150)
    gate.row(seen.shells == 0 and VDist3(stood, gun:GetPosition()) < 1, 'nor when it is ordered to attack it; it stands where it is')
    IssueClearCommands({ gun })
    IssueMove({ gun }, Vector(x + 24, 0, z + 4 + reach * 0.4))
    IssueAttack({ gun }, seen.target)
    for _ = 1, 400 do
        if seen.there > 0 then break end
        WaitTicks(1)
    end
    gate.row(seen.there > 0 and seen.from < reach, 'from nearer it does: ' .. seen.shells .. ' shells, the last from '
        .. string.format('%.1f away, and %.1f is as far as they get', seen.from or -1, reach))
    gate.done()
end)
