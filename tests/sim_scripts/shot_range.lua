-- A shot whose weapon gives it so many flights to the end of its range
-- (ProjectileLifetimeUsesMultiplier) gets there. It makes a move in the tick it is made in and
-- one in every tick of its life, the last one too. Every weapon of the game that is mounted, by
-- what its blueprint says; and every gunship at a tank that stands still.
gate.want = 4
gate.ticks = 40000

local function site(size)
    local w = ScenarioInfo.size[1]
    for z = 40, w - 40 - size, 8 do
        for x = 40, w - 40 - size, 8 do
            local good, h = true, GetTerrainHeight(x, z)
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - h) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

local function has(bp, category)
    for _, one in bp.Categories or {} do if one == category then return true end end
end
local function flights(w)
    local n = w.ProjectileLifetimeUsesMultiplier
    return n and n > 0 and (w.MuzzleVelocity or 0) > 0 and w.MaxRadius and (w.ProjectileId or '') ~= '' and n
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(60)
    local h = GetSurfaceHeight(x + 30, z + 30)

    -- One shot of each weapon, at nothing and through whatever is in its way. What else would
    -- end it is taken away: the height it bursts at, and the script that ends a missile soon
    -- after it has lost its target.
    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and bp.Categories and bp.Weapon and not string.find(id, '/') then
            for _, w in bp.Weapon do
                if flights(w) then table.insert(ids, id) break end
            end
        end
    end
    table.sort(ids)
    local shots, waiting = {}, 0
    local function follow(name, w, shot)
        shot:SetCollision(false)
        shot:ChangeDetonateAboveHeight(0)
        shot:ChangeDetonateBelowHeight(0)
        shot.OnLostTarget = function() end
        shot:TrackTarget(false) -- straight on, for a turn costs speed
        local it = { name = name, w = w, moves = 0, way = 0 }
        table.insert(shots, it)
        waiting = waiting + 1
        shot.OnImpact = function(self, kind)
            it.kind = kind
            self:Destroy()
        end
        local p = shot:GetPosition()
        local x0, y0, z0 = p[1], p[2], p[3]
        ForkThread(function()
            while not shot:BeenDestroyed() and it.moves < 2000 do
                WaitTicks(1)
                if shot:BeenDestroyed() then break end
                local at = shot:GetPosition()
                local step = VDist3(at, { x0, y0, z0 })
                if step > 0 then it.moves = it.moves + 1 end
                it.way = it.way + step
                x0, y0, z0 = at[1], at[2], at[3]
            end
            waiting = waiting - 1
        end)
    end
    for _, id in ids do
        local unit = CreateUnitHPR(id, 'ARMY_1', x + 30, h, z + 30, 0, 0, 0)
        for i = 1, unit:GetWeaponCount() do
            local weapon = unit:GetWeapon(i)
            local w = weapon:GetBlueprint()
            if flights(w) then
                local rack = w.RackBones and w.RackBones[1]
                weapon:SetTargetGround(Vector(x + 30, h, z + 2000)) -- without a target what homes does not begin
                local shot = moho.weapon_methods.CreateProjectile(weapon, rack and rack.MuzzleBones[1] or -1)
                follow(id .. ' ' .. tostring(w.Label), w, shot)
            end
        end
        unit:Destroy()
        WaitTicks(1)
    end
    while waiting > 0 do WaitTicks(1) end
    local wrong, short, judged = 0, 0, 0
    for _, it in shots do
        local w = it.w
        local life = flights(w) * w.MaxRadius / w.MuzzleVelocity * 10
        if math.abs(it.moves - 1 - life) > 0.501 or it.kind ~= 'Air' and it.kind ~= 'Underwater' then
            wrong = wrong + 1
            LOG(string.format('  %s: a life of %.2f ticks, %d moves, ends as %s', it.name, life, it.moves, tostring(it.kind)))
        end
        if flights(w) >= 1 then
            judged = judged + 1
            if it.way < w.MaxRadius then
                short = short + 1
                LOG(string.format('  %s: flies %.1f of its %.1f, %d moves', it.name, it.way, w.MaxRadius, it.moves))
            end
        end
    end
    gate.row(table.getn(shots) > 50 and wrong == 0, table.getn(shots) .. ' weapons of ' .. table.getn(ids)
        .. ' units: ' .. wrong .. ' shots do not make one move more than their life has ticks')
    gate.row(judged > 50 and short == 0, judged .. ' of them live for a whole flight or more: ' .. short .. ' end short of their range')

    -- Gunships. How wide the scatter is at the end of the range is in the blueprint too. A
    -- rocket that zigzags flies straight as long as it cannot turn.
    SetAlliance(1, 2, 'Enemy')
    local tank = CreateUnitHPR('uel0201', 'ARMY_2', x + 30, h, z + 30, 0, 0, 0)
    tank:SetMaxHealth(1000000)
    tank:SetHealth(tank, 1000000)
    tank:SetFireState(1)
    local half = math.min(tank:GetBlueprint().SizeX, tank:GetBlueprint().SizeY, tank:GetBlueprint().SizeZ) / 2
    local tried, worst, worst_name = 0, 1, 'none'
    for _, id in ids do
        local bp = __blueprints[id]
        if has(bp, 'AIR') and has(bp, 'GROUNDATTACK') and has(bp, 'MOBILE') then
            local gun = CreateUnitHPR(id, 'ARMY_1', x + 12, h + 10, z + 30, 0, 1.57, 0)
            gun:SetCanTakeDamage(false)
            local fired, hit = 0, 0
            for i = 1, gun:GetWeaponCount() do
                local weapon = gun:GetWeapon(i)
                local w = weapon:GetBlueprint()
                local scatter = (w.FiringRandomness or 0) * math.pi / 180 * w.MaxRadius
                local caps = w.FireTargetLayerCapsTable and w.FireTargetLayerCapsTable.Air
                local shot = flights(w) and __blueprints[string.lower(w.ProjectileId)].Physics
                if flights(w) and caps and string.find(caps, 'Land') and scatter * 2 < half
                    and ((shot.MaxZigZag or 0) == 0 or (shot.TurnRate or 0) == 0) then
                    local shipped = weapon.CreateProjectile
                    weapon.CreateProjectile = function(self, bone)
                        local shot = shipped(self, bone)
                        local told = shot.OnImpact
                        shot.OnImpact = function(it, kind, other)
                            fired = fired + 1
                            if other == tank then hit = hit + 1 end
                            return told(it, kind, other)
                        end
                        return shot
                    end
                end
            end
            WaitTicks(5)
            IssueAttack({ gun }, tank)
            WaitTicks(300)
            if fired > 0 then
                tried = tried + 1
                LOG(string.format('  %s: %d of %d shots hit the tank', id, hit, fired))
                if hit / fired < worst then worst, worst_name = hit / fired, id end
            end
            gun:Destroy()
            WaitTicks(3)
        end
    end
    gate.row(tried >= 3, tried .. ' gunships fired at the tank')
    gate.row(tried > 0 and worst >= 0.95, 'the worst of them hit it with ' .. math.floor(worst * 100) .. ' of 100 shots: ' .. worst_name)
    gate.done()
end)
