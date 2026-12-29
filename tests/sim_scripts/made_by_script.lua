-- What a script makes without a direction leaves along the one its blueprint draws, not along
-- its maker's nose (exe 0x00690e32 to 0x00690e4a, 0x00691008; FAF 0x0068a3a2). At a bone the
-- direction as drawn is multiplied by the speed (0x00691509), so debris goes up at the speed
-- its blueprint says and faster the wider it is thrown. And without a place it is made at the
-- blueprint's, from its maker (0x00690d17): the mushrooms of the Aeon and the Cybran missile
-- stand 3 up.
gate.want = 10
gate.ticks = 4000

local function long(x, y, z) return math.sqrt(x * x + y * y + z * z) end
-- How high it must have come: its speed, along the flattest direction there is.
local function least_way_up(bp)
    local p = bp.Physics
    local wide_x, wide_z = p.DirectionXRange or 1.5, p.DirectionZRange or 1.5
    return (p.InitialSpeed or 1) / long(wide_x, 1, wide_z)
end

ForkThread(function()
    WaitTicks(1)
    local x, z
    for tz = 100, 800, 20 do
        for tx = 100, 700, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 60, tz - 60, tx + 300, tz + 100)) or {}) == 0 then x, z = tx, tz end
        end
    end
    local sea = GetSurfaceHeight(x, z)
    FlattenMapRect(x - 40, z - 40, 320, 100, sea + 3)
    WaitTicks(5)

    local function watch(maker, name)
        local make = maker.CreateProjectile
        maker.CreateProjectile = function(self, bp, a, b, c, d, e, f)
            local made = make(self, bp, a, b, c, d, e, f)
            if string.find(string.lower(bp), 'inainoeffectcontroller') and not maker.carrier then
                maker.carrier = made
                local from = { unpack(made:GetPosition()) }
                ForkThread(function()
                    WaitTicks(50)
                    local p = made:GetPosition()
                    local up, need = p[2] - from[2], 4.9 * least_way_up(made:GetBlueprint())
                    gate.row(not made:BeenDestroyed() and p[2] > GetTerrainHeight(p[1], p[3]) and up > need, 'the effect of ' .. name .. ' is '
                        .. p[2] - GetTerrainHeight(p[1], p[3]) .. ' over the ground before its main blast; it rose ' .. up .. ', at least ' .. need)
                    maker.done = true
                end)
            end
            return made
        end
    end

    -- A real launch, a real hit.
    local base = CreateUnitHPR('xsb2305', 'ARMY_1', x, sea + 3, z, 0, 0, 0)
    base:SetCanTakeDamage(false)
    base:SetCanBeKilled(false)
    local missile
    for i = 1, base:GetWeaponCount() do
        local gun = base:GetWeapon(i)
        if gun:GetBlueprint().NukeWeapon then
            local make = gun.CreateProjectileAtMuzzle
            gun.CreateProjectileAtMuzzle = function(self, muzzle)
                local shot = make(self, muzzle)
                if shot and not missile then
                    missile = shot
                    watch(shot, "the missile's hit")
                end
                return shot
            end
        end
    end
    WaitTicks(5)
    base:GiveNukeSiloAmmo(1)
    IssueNuke({ base }, Vector(x + 220, sea + 3, z))
    local waited = 0
    while waited < 2000 and not (missile and missile.done) do
        WaitTicks(1)
        waited = waited + 1
    end
    gate.row(missile and missile.done and true or false, 'the missile came down after ' .. waited .. ' ticks at most')

    -- Its other maker: the commander that dies.
    local acu = CreateUnitHPR('xsl0001', 'ARMY_2', x + 100, sea + 3, z, 0, 0, 0)
    WaitTicks(5)
    watch(acu, "a commander's death")
    acu:Kill()
    waited = 0
    while waited < 600 and not acu.done do
        WaitTicks(1)
        waited = waited + 1
    end

    -- Sixty of each, looked at as they are made.
    local u = CreateUnitHPR('uel0201', 'ARMY_1', x, sea + 3, z + 40, 0, 0, 0)
    WaitTicks(5)
    local fire = '/effects/entities/DestructionFire01/DestructionFire01_proj.bp'
    local up, slow, fast, p = 60, 1000, 0, nil
    for _ = 1, 60 do
        local made = u:CreateProjectile(fire, 0, 0, 0, nil, nil, nil)
        p = made:GetBlueprint().Physics
        local vx, vy, vz = made:GetVelocity()
        if vy <= 0 then up = up - 1 end
        slow, fast = math.min(slow, long(vx, vy, vz) * 10), math.max(fast, long(vx, vy, vz) * 10)
        made:Destroy()
    end
    gate.row(up == 60 and p.DirectionY > p.DirectionYRange, 'of 60 flames of a wreck ' .. up .. ' go up')
    gate.row(slow >= p.InitialSpeed - p.InitialSpeedRange - 0.01 and fast <= p.InitialSpeed + p.InitialSpeedRange + 0.01, 'at '
        .. slow .. ' to ' .. fast .. '; the blueprint says ' .. p.InitialSpeed .. ' and ' .. p.InitialSpeedRange .. ' either way')

    slow, fast = 1000, 0
    local quick = 0
    for _ = 1, 60 do
        local made = u:CreateProjectileAtBone('/effects/entities/DebrisBoneAttachLow01/DebrisBoneAttachLow01_proj.bp', 0)
        p = made:GetBlueprint().Physics
        local vx, vy, vz = made:GetVelocity()
        slow, fast = math.min(slow, vy * 10), math.max(fast, vy * 10)
        quick = math.max(quick, long(vx, vy, vz) * 10)
        made:Destroy()
    end
    local low, high = (p.InitialSpeed - p.InitialSpeedRange) * p.DirectionY, (p.InitialSpeed + p.InitialSpeedRange) * p.DirectionY
    gate.row(slow >= low - 0.01 and fast <= high + 0.01 and quick > high, 'debris goes up at ' .. slow .. ' to ' .. fast
        .. ', by its blueprint ' .. low .. ' to ' .. high .. ', and at ' .. quick .. ' where it is thrown widest')

    -- The effects as a hit makes them: vanilla starts them by PassData, FAF by a thread.
    for _, case in { { 'AIFQuantumWarhead02', { 'QuantumWarheadEffect01' } },
        { 'CIFEMPFluxWarhead02', { 'EMPFluxWarheadEffect01', 'EMPFluxWarheadEffect02', 'EMPFluxWarheadEffect03' } } } do
        local name, parts = unpack(case)
        local hit = u:CreateProjectile('/projectiles/' .. name .. '/' .. name .. '_proj.bp', 0, 0, 0, nil, nil, nil)
        hit:SetCollision(false)
        local found = {}
        local make = hit.CreateProjectile
        hit.CreateProjectile = function(self, bp, a, b, c, d, e, f)
            local made = make(self, bp, a, b, c, d, e, f)
            local from, p = self:GetPosition(), made:GetPosition()
            for _, part in parts do
                if string.find(bp, part) then found[part] = { p[2] - from[2], made:GetBlueprint().Physics.PositionY, VDist2(p[1], p[3], from[1], from[3]) } end
            end
            return made
        end
        hit:PassDamageData({ DamageRadius = 1, DamageAmount = 0, DamageType = 'Normal' })
        if hit.PassData then hit:PassData({}) end
        if hit.EffectThread then hit:ForkThread(hit.EffectThread) end
        WaitTicks(120)
        for _, part in parts do
            local at = found[part]
            gate.row(at and at[2] > 0 and math.abs(at[1] - at[2]) < 0.001 and at[3] < 0.001 and true or false, part .. ' is made '
                .. (at and at[1] .. ' over the hit; its blueprint says ' .. at[2] or 'nowhere'))
        end
        if not hit:BeenDestroyed() then hit:Destroy() end
    end
    gate.done()
end)
