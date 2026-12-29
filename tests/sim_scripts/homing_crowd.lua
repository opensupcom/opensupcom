-- Several launchers against several targets. When a unit is killed every missile and every
-- torpedo that is on its way to it loses it at once (exe 0x005e94e0, asked by the shot's motion
-- at 0x006a3391), though it still falls or sinks. One shooter and one target show nothing of
-- it. CROWD, set before this, asks for other scenes and leaves a line for each.
local FAF = __blueprints['drlk001'] ~= nil
local CROWD = rawget(_G, 'CROWD')
local SCENES = CROWD and CROWD.scenes or {
    -- who shoots, how many, at what, how many of them, on what
    { FAF and 'drlk001' or 'ueb2304', 8, 'uea0103', 16, 'Air' },
    { 'uab2304', 8, 'uea0103', 16, 'Air' },
    { 'ura0204', 8, 'ues0103', 6, 'Water' },
}
gate.want = CROWD and 1 or table.getn(SCENES) + 2
gate.ticks = table.getn(SCENES) * 1500 + 500

local LAND, SEA, Z = 230, 640, 760
local function alive(u) return u and not u:BeenDestroyed() and not u:IsDead() end
local function high(u)
    local p = u:GetPosition(0)
    u:SetPosition({ p[1], GetSurfaceHeight(p[1], p[3]) + (u:GetBlueprint().Physics.Elevation or 18), p[3] }, true)
end

local shots -- of this scene
local late = {}

local function follow(shot, gun)
    local one = { shot = shot, gun = gun, foe = gun:GetCurrentTarget(), made = GetGameTick(), lost = 0, taken = 0 }
    table.insert(shots, one)
    -- What homes does not begin when its target is dead already.
    local homes = shot:GetBlueprint().Physics.TrackTarget
    if shot:BeenDestroyed() then
        one.ended = 'unborn'
        one.odd = alive(one.foe) or not homes
        return
    end
    one.odd = homes and not alive(one.foe)
    local impact, lose, take = shot.OnImpact, shot.OnLostTarget, shot.SetNewTarget
    shot.OnImpact = function(self, kind, other)
        if not one.ended then
            one.ended, one.hit, one.at = kind, other, GetGameTick()
            one.wreck = other and other.IsDead and other:IsDead()
        end
        return impact(self, kind, other)
    end
    shot.OnLostTarget = function(self)
        one.lost, one.told = one.lost + 1, GetGameTick()
        if one.foe and alive(one.foe) then one.early = true end
        if lose then return lose(self) end
    end
    shot.SetNewTarget = function(self, foe)
        one.foe, one.dead = foe, nil
        if alive(foe) then one.taken = one.taken + 1 end
        return take(self, foe)
    end
end

local function arm(u)
    u:SetCanTakeDamage(false)
    u:SetCanBeKilled(false)
    for i = 1, u:GetWeaponCount() do
        local gun = u:GetWeapon(i)
        local make = gun.CreateProjectileForWeapon
        if make then
            gun.CreateProjectileForWeapon = function(self, ...)
                local shot = make(self, unpack(arg))
                if shot and shot.GetTrackingTarget and self:GetCurrentTarget() then follow(shot, self) end
                return shot
            end
        end
    end
end

local function scene(id, n, foe_id, m, layer)
    shots = {}
    local west = (layer == 'Water' or EntityCategoryContains(categories.NAVAL, id)) and SEA or LAND
    local z = Z
    local flies = __blueprints[id].Physics.MotionType == 'RULEUMT_Air'
    local guns, foes, gone = {}, {}, nil
    for i = 0, n - 1 do
        local x, y = west + 8 * math.mod(i, 4) - (flies and 90 or 0), z + 8 * math.floor(i / 4)
        local u = CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, y), y, 0, math.pi / 2, 0)
        if flies then high(u) end
        arm(u)
        table.insert(guns, u)
    end
    WaitTicks(20)
    local far = layer == 'Air' and 110 or 60
    for i = 0, m - 1 do
        local x, y = west + far + 5 * math.floor(i / 4), z - 12 + 9 * math.mod(i, 4)
        local u = CreateUnitHPR(foe_id, 'ARMY_2', x, GetSurfaceHeight(x, y), y, 0, -math.pi / 2, 0)
        if layer == 'Air' then high(u) end
        u:SetFireState(1)
        for k = 1, u:GetWeaponCount() do u:GetWeapon(k):SetEnabled(false) end
        table.insert(foes, u)
    end
    WaitTicks(1)
    local begun = GetGameTick()
    if layer == 'Air' then
        IssuePatrol(foes, { west - 70, GetSurfaceHeight(west - 70, z), z })
        IssuePatrol(foes, { west + 80, GetSurfaceHeight(west + 80, z), z })
    end
    if flies then for i, u in guns do IssueAttack({ u }, foes[math.mod(i - 1, m) + 1]) end end
    local over
    for _ = 1, 1200 do
        WaitTicks(1)
        local now = GetGameTick()
        -- What it was sent at is dead, so in this tick or the next it hears of it, or it is over.
        for _, one in shots do
            if not one.ended then
                if one.shot:BeenDestroyed() then one.ended = 'vanished'
                elseif one.foe and alive(one.foe) then one.homes = one.shot:GetTrackingTarget() ~= nil
                elseif one.homes and one.foe and not one.dead then one.dead = now one.orphan = true end
                if one.dead and not one.late and now >= one.dead + 2 and (one.told or 0) < one.dead - 1 and not one.ended then
                    one.late = true
                end
            end
        end
        if flies then
            for _, u in guns do
                if table.getn(u:GetCommandQueue()) == 0 then
                    for _, foe in foes do if alive(foe) then IssueAttack({ u }, foe) break end end
                end
            end
        end
        local left = 0
        for _, foe in foes do if alive(foe) then left = left + 1 end end
        if left == 0 and not gone then gone = now - begun end
        local flying = 0
        for _, one in shots do if not one.ended then flying = flying + 1 end end
        if left == 0 and (flying == 0 or now > begun + gone + 100) then break end
    end
    local t = { orphans = 0, late = 0, early = 0, odd = 0, taken = 0, ground = 0, wreck = 0, foe = 0, unborn = 0, gone = 0, other = 0 }
    for _, one in shots do
        if one.orphan then t.orphans = t.orphans + 1 end
        if one.late then t.late = t.late + 1 end
        if one.early then t.early = t.early + 1 end
        if one.odd then t.odd = t.odd + 1 end
        if one.taken > 0 then t.taken = t.taken + 1 end
        local e = one.ended or 'gone'
        if e == 'Terrain' or e == 'Water' or e == 'Underwater' then t.ground = t.ground + 1
            if CROWD then LOG(string.format('CROWD ground|%s|lost %d, last %s ticks before the end|took %d|its foe %s|flew %d|homed %s', id, one.lost, one.told and tostring(one.at - one.told) or '-', one.taken, one.foe and (alive(one.foe) and 'lives' or 'dead') or 'none', one.at - one.made, tostring(one.homes))) end
        elseif e == 'unborn' then t.unborn = t.unborn + 1
        elseif e == 'vanished' or e == 'gone' or e == 'Air' then t.gone = t.gone + 1
        elseif one.wreck then t.wreck = t.wreck + 1
        elseif one.hit then t.foe = t.foe + 1
        else t.other = t.other + 1 end
    end
    local text = string.format('%d %s at %d %s: all down after %s ticks; %d shots, of them %d hit, %d into a wreck, %d into the ground, %d ended by themselves, %d not begun, %d other; '
        .. 'for %d the target was killed on the way, %d of them flew on after it, %d took another, %d lost one that lived, %d should have begun or not',
        n, id, m, foe_id, tostring(gone), table.getn(shots), t.foe, t.wreck, t.ground, t.gone, t.unborn, t.other, t.orphans, t.late, t.taken, t.early, t.odd)
    LOG('CROWD ' .. text)
    for _, u in guns do if not u:BeenDestroyed() then u:Destroy() end end
    for _, u in foes do if not u:BeenDestroyed() then u:Destroy() end end
    WaitTicks(5)
    return t, text
end

-- FAF's Loyalist destroys a missile and makes another of it, at that same one: it is a target for as
-- long as it exists, so the new missile begins.
local function turned_round()
    local x, z, made, begun = LAND, Z, 0, 0
    local function place(id, army, dx, dz)
        local u = CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        u:SetCanTakeDamage(false)
        return u
    end
    local bot, silo, home = place('url0303', 'ARMY_1', 0, 0), place('ueb2108', 'ARMY_2', -120, 0), place('urb1101', 'ARMY_1', 6, 5)
    for i = 1, bot:GetWeaponCount() do
        local gun = bot:GetWeapon(i)
        if gun.RedirectBehaviorThread then
            gun.CreateProjectile = function(self, bone)
                local shot = moho.weapon_methods.CreateProjectile(self, bone)
                made = made + 1
                if not shot:BeenDestroyed() then begun = begun + 1 end
                return shot
            end
        end
    end
    WaitTicks(10)
    silo:GiveTacticalSiloAmmo(4)
    for _ = 1, 4 do IssueTactical({ silo }, home) end
    for _ = 1, 500 do
        WaitTicks(1)
        if made >= 2 then break end
    end
    for _, u in { bot, silo, home } do u:Destroy() end
    return made, begun
end

ForkThread(function()
    WaitTicks(5)
    local orphans = 0
    for _, s in SCENES do
        local t, text = scene(unpack(s))
        orphans = orphans + t.orphans
        if not CROWD then gate.row(t.orphans > 0 and t.late == 0 and t.early == 0 and t.odd == 0, text) end
    end
    gate.row(orphans >= (CROWD and 0 or 10), orphans .. ' lost their target to another shot')
    if not CROWD then
        local made, begun = turned_round()
        gate.row(begun == made and (made > 0 or not FAF), 'a Loyalist turns ' .. made .. ' missiles round, and ' .. begun .. ' of them begin')
    end
    gate.done()
end)
