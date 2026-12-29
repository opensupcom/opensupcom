-- A target is led at the speed of the shot. A weapon whose blueprint states no MuzzleVelocity
-- has none, and aims at the target itself (exe 0x005260a2 and 0x00637d80, FAF 0x0051f5a2 and
-- 0x006312b0). That is so for nearly every beam.
-- By the blueprints of the mounted game: every such beam at a target that stands and at one
-- that drives across, and every tower that shoots missiles down with a beam against one missile
-- of each launcher, and against two at once.
gate.want = 6
gate.ticks = 40000

local CX, CZ = 512, 512
local sea

local function field(water)
    local g = water and sea - 20 or sea + 5
    FlattenMapRect(CX - 100, CZ - 60, 200, 120, g)
    WaitTicks(3)
    return water and sea or g
end
-- All but the commanders: an army without one is defeated, and its towers go with it.
local function clear()
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    WaitTicks(3)
end
local function has(bp, c)
    for _, o in bp.Categories or {} do if o == c then return true end end
    return false
end
local function units()
    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and bp.Weapon and bp.Categories and not string.find(id, '[/_]') then table.insert(ids, id) end
    end
    table.sort(ids)
    return ids
end
local function only(unit, label)
    local found
    for i = 1, unit:GetWeaponCount() do
        local one = unit:GetWeapon(i)
        local name = one:GetBlueprint().Label
        if name == label then found = one elseif name then unit:SetWeaponEnabledByLabel(name, false) end
    end
    return found
end

-- The share of a weapon's casts that meet a target that stands, or drives to and fro.
local function share(id, w, water, drives)
    local ground = field(water)
    local range = math.max((w.MinRadius or 0) + 4, w.MaxRadius * 0.6)
    local x, reach = CX + range / 2, math.min(45, w.MaxRadius * 0.7)
    local target = CreateUnitHPR(water and 'ues0201' or 'uel0201', 'ARMY_2', x, ground, CZ, 0, 0, 0)
    target:SetMaxHealth(10000000)
    target:SetHealth(target, 10000000)
    target:SetFireState(1)
    only(target, 'none of them')
    if drives then
        for _ = 1, 30 do
            IssueMove({ target }, { x, ground, CZ + reach })
            IssueMove({ target }, { x, ground, CZ - reach })
        end
    end
    local gun = CreateUnitHPR(id, 'ARMY_1', CX - range / 2, ground, CZ, 0, math.pi / 2, 0)
    gun:SetCanTakeDamage(false)
    if water and gun:GetCurrentLayer() ~= 'Water' then
        IssueDive({ gun })
        WaitTicks(80)
    end
    local weapon, casts, met = only(gun, w.Label), 0, 0
    if not weapon.Beams then
        clear()
        return 0, 0
    end
    for _, b in weapon.Beams do
        local told = b.Beam.OnImpact
        b.Beam.OnImpact = function(self, kind, other)
            casts = casts + 1
            if other == target then met = met + 1 end
            return told(self, kind, other)
        end
    end
    WaitTicks(20)
    IssueAttack({ gun }, target)
    WaitTicks(250)
    clear()
    return casts, met
end

-- One missile of a launcher, or one of each of several at once, at a factory with a tower
-- beside it or none. How many of them were shot down, how many beams were cast, and for how
-- long a missile was in the tower's ring.
local function volley(id, label, count, tower, tw)
    local ground = field(false)
    local w
    for _, one in __blueprints[id].Weapon do if one.Label == label then w = one end end
    local range = math.min(110, math.max((w.MinRadius or 0) + 15, w.MaxRadius * 0.7))
    local x = CX + range / 2
    local target = CreateUnitHPR('ueb0101', 'ARMY_1', x, ground, CZ, 0, 0, 0)
    target:SetMaxHealth(10000000)
    target:SetHealth(target, 10000000)
    local down, casts, ring, live, seen = 0, 0, 0, {}, 0
    local at = { x - 7, ground, CZ }
    if tower then
        local def = CreateUnitHPR(tower, 'ARMY_1', at[1], at[2], at[3], 0, 0, 0)
        def:SetCanTakeDamage(false)
        for i = 1, def:GetWeaponCount() do
            for _, b in def:GetWeapon(i).Beams or {} do
                local told = b.Beam.OnImpact
                b.Beam.OnImpact = function(self, kind, other) casts = casts + 1 return told(self, kind, other) end
            end
        end
    end
    WaitTicks(20)
    for i = 1, count do
        local gun = CreateUnitHPR(id, 'ARMY_2', CX - range / 2, ground, CZ + 8 * (i - (count + 1) / 2), 0, math.pi / 2, 0)
        gun:SetCanTakeDamage(false)
        local weapon, first = only(gun, label), true
        local shipped = weapon.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            local shot = shipped(self, bone)
            if not first then
                -- One missile only: the rest of a salvo is taken away at its birth.
                ForkThread(function() if not shot:BeenDestroyed() then shot:Destroy() end end)
                return shot
            end
            first = false
            seen = seen + 1
            table.insert(live, shot)
            local ended, hurt = false, shot.OnImpact
            local dies = shot.OnDestroy
            shot.OnImpact = function(it, kind, other) ended = true return hurt(it, kind, other) end
            shot.OnDestroy = function(it) if not ended then down = down + 1 end return dies(it) end
            -- What a missile splits into is shot at as well.
            local split = shot.CreateChildProjectile
            shot.CreateChildProjectile = function(it, bp)
                local child = split(it, bp)
                table.insert(live, child)
                return child
            end
            return shot
        end
        if w.CountedProjectile then
            gun:GiveTacticalSiloAmmo(1)
            IssueTactical({ gun }, target)
        else IssueAttack({ gun }, target) end
    end
    for tick = 1, 700 do
        WaitTicks(1)
        local flies, inside = seen < count, false
        for _, shot in live do
            if not shot:BeenDestroyed() then
                flies = true
                local p = shot:GetPosition()
                local d = VDist2(p[1], p[3], at[1], at[3])
                inside = inside or d <= tw.MaxRadius and d >= (tw.MinRadius or 0)
            end
        end
        if inside then ring = ring + 1 end
        if not flies then break end
    end
    clear()
    return seen, down, casts, ring
end

ForkThread(function()
    WaitTicks(1)
    SetAlliance(1, 2, 'Enemy')
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    clear()

    local beams, behind = 0, 0
    local towers, launchers = {}, {}
    for _, id in units() do
        local bp = __blueprints[id]
        for _, w in bp.Weapon do
            local shot = w.ProjectileId and __blueprints[string.lower(w.ProjectileId)]
            if w.TargetType == 'RULEWTT_Projectile' then
                if has(bp, 'STRUCTURE') and (w.BeamLifetime or 0) > 0 and string.find(w.TargetRestrictOnlyAllow or '', 'TACTICAL') then table.insert(towers, { id, w }) end
            elseif w.BeamLifetime and not w.MuzzleVelocity and w.Turreted and w.LeadTarget ~= false and (w.Damage or 0) > 1
                and not has(bp, 'AIR') and not has(bp, 'COMMAND') and not has(bp, 'SATELLITE') then
                local water = has(bp, 'NAVAL')
                local n0, met0 = share(id, w, water, false)
                local n1, met1 = share(id, w, water, true)
                -- What sits astern does not bear on a target ahead.
                if n0 > 0 and n1 > 0 then
                    beams = beams + 1
                    local good = met0 > 0 and met1 / n1 >= 0.5 * met0 / n0
                    if not good then behind = behind + 1 end
                    LOG(string.format('  %s %s: %d of %d casts meet what stands, %d of %d what drives%s', id, tostring(w.Label), met0, n0, met1, n1,
                        good and '' or ': BESIDE IT'))
                end
            elseif shot and has(shot, 'TACTICAL') and has(shot, 'MISSILE') and shot.Defense and (shot.Defense.Health or 0) > 0
                and not has(bp, 'COMMAND') and not has(bp, 'SUBCOMMANDER') and not w.EnabledByEnhancement and w.Label
                and (has(bp, 'STRUCTURE') or has(bp, 'LAND')) and w.FireTargetLayerCapsTable and (w.MaxRadius or 0) > 0 then
                table.insert(launchers, { id, w.Label, shot.Defense.Health })
            end
        end
    end
    gate.row(beams >= 4 and behind == 0, beams .. ' beams without a speed at a target that drives: ' .. behind .. ' meet it less than half as often as one that stands')

    gate.row(table.getn(towers) > 0 and table.getn(launchers) >= 4, table.getn(towers) .. ' towers shoot missiles with a beam, ' .. table.getn(launchers) .. ' launchers')
    local flown, arrived, judged, stopped, pairs2, too_good = 0, 0, 0, 0, 0, 0
    local many = 0
    for _, t in towers do
        local tower, tw = unpack(t)
        local reload = math.max(1, math.floor(10 / tw.RateOfFire + 0.5))
        for _, l in launchers do
            local id, label, health = unpack(l)
            local need = math.ceil(health / tw.Damage)
            local n, down, _, ring = volley(id, label, 1, nil, tw)
            flown = flown + n
            arrived = arrived + n - down
            -- It has to see the missile first and to turn to it.
            local late = math.ceil((tw.TargetCheckInterval or 0.5) * 10) + 5
            local lets = n == 1 and ring >= late + (need - 1) * reload
            local n1, down1, casts1 = volley(id, label, 1, tower, tw)
            if lets then
                judged = judged + 1
                stopped = stopped + down1
            end
            -- Two at once: no more than the beams it has time for.
            local n2, down2, casts2, ring2 = volley(id, label, 2, tower, tw)
            local most = math.floor(ring2 / reload) + 1
            pairs2 = pairs2 + 1
            if casts2 > most or down2 * need > casts2 then too_good = too_good + 1 end
            many = many + casts2
            LOG(string.format('  %s against %s %s: %d ticks in its ring, a beam each %d, %d to kill%s: %d of %d shot down by %d beams; of two at once %d by %d in %d ticks', tower, id, label,
                ring, reload, need, lets and '' or ' (no time for it)', down1, n1, casts1, down2, casts2, ring2))
        end
    end
    gate.row(flown >= 4 and arrived == flown, arrived .. ' of ' .. flown .. ' missiles arrive where there is no tower')
    gate.row(judged >= 4, judged .. ' launchers send what the tower has the time to stop')
    gate.row(judged > 0 and stopped * 10 >= judged * 9, 'the tower stops ' .. stopped .. ' of these ' .. judged)
    gate.row(many > 0 and too_good == 0, 'of ' .. pairs2 .. ' pairs at once ' .. too_good .. ' were met by more beams than its reload allows')
    gate.done()
end)
