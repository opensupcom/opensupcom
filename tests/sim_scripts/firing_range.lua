-- The firing range: every weapon that fires by itself, of every unit a player can build, at a
-- target on each layer it states. What came off the target's health is held against what its
-- blueprint says the shots carry. No weapon may fire and do nothing.
-- As a test it is short: a target that stands, near the end of the weapon's reach, no scatter,
-- a few seconds each. Who does not fire at all is every_unit's business. tools/firing_range.py
-- sets RANGE and asks more: a minute each, targets that cross, other distances, a slope, a
-- shooter that drives; and ranks what comes of it.
--   shard, of   this part of the units
--   only        { [id] = true }: these units
--   ticks       how long it fires
--   at          the share of its reach to the target
--   steady      without FiringRandomness
--   alone       its other weapons are off
--   drives      the shooter goes to and fro
--   slope       the land rises that much an ogrid
--   crosses     targets that move as well
--   trace       a line for every shot and its end
local RANGE = rawget(_G, 'RANGE')
local GATE = not RANGE
local CLOSER = 0.4 -- where a weapon that does not do it far off gets another try
RANGE = RANGE or { shard = 0, of = 1, ticks = 50, at = 0.9, steady = true, slope = 0 }
gate.want = GATE and 6 or 1
gate.ticks = GATE and 150000 or 4000000

local LANE_LAND, LANE_SEA, SHORE, WEST = 300, 740, 512, 150
local HEALTH = 200000
-- What stands there or crosses; the first that the weapon may shoot at.
local FOES = {
    Land = { { 'uel0202', 'ueb1101', 'uel0401' }, { 'uel0202', 'uel0401' } }, Water = { { 'ues0103', 'ues0302' }, { 'ues0103', 'ues0302' } },
    Sub = { { 'ues0203' }, { 'ues0203' } }, Seabed = { { 'url0203' }, { 'url0203' } },
    Air = { { 'uea0203', 'uea0103' }, { 'uea0103', 'uea0203' } },
}
local function may(w, id)
    local only, never = w.TargetRestrictOnlyAllow or '', w.TargetRestrictDisallow or ''
    if only ~= '' and not EntityCategoryContains(ParseEntityCategory(only), id) then return false end
    return not (never ~= '' and EntityCategoryContains(ParseEntityCategory(never), id))
end
local function foe_for(w, layer, moves)
    for _, id in FOES[layer][moves and 2 or 1] do if may(w, id) then return id end end
end
local LAYERS = { 'Land', 'Water', 'Sub', 'Seabed', 'Air' }
local function alive(u) return u and not u:BeenDestroyed() and not u:IsDead() end
-- Asked without a bone, an entity gives the one table it keeps for this (exe 0x00696852), and FAF's
-- bombers keep it with what they reckoned in it. A bone's place is a copy.
local function where(entity) return entity:GetPosition(0) end
local function at(x, z) return { x, GetSurfaceHeight(x, z), z } end
local function has(bp, category)
    for _, c in bp.Categories or {} do if c == category then return true end end
    return false
end
local function round(v) return math.floor(v + 0.5) end
local function beat(v) return v > 0 and math.max(0.1, round(v * 10) / 10) or 0 end

-- What a player can build, from the commanders on.
local function buildable()
    local seen, todo, ids = {}, {}, {}
    local function found(id)
        if __blueprints[id] and not seen[id] then
            seen[id] = true
            table.insert(todo, id)
            table.insert(ids, id)
        end
    end
    for _, id in { 'uel0001', 'url0001', 'ual0001', 'xsl0001' } do found(id) end
    while todo[1] do
        local bp, texts = __blueprints[table.remove(todo)], {}
        local function add(text)
            if type(text) == 'table' then for _, one in text do add(one) end
            elseif type(text) == 'string' then table.insert(texts, text) end
        end
        if bp.Economy then add(bp.Economy.BuildableCategory) end
        for _, e in bp.Enhancements or {} do if type(e) == 'table' then add(e.BuildableCategoryAdds) end end
        for _, text in texts do
            for _, id in EntityCategoryGetUnitList(ParseEntityCategory(text)) or {} do found(id) end
        end
    end
    table.sort(ids)
    return ids
end

-- The layers a unit can shoot from, the usual one first.
local function stands(bp)
    local m = bp.Physics.MotionType
    if m == 'RULEUMT_Air' then return { 'Air' } end
    if m == 'RULEUMT_SurfacingSub' then return { 'Sub', 'Water' } end
    if m == 'RULEUMT_Water' then return { 'Water' } end
    if m == 'RULEUMT_None' or not m then
        local caps, out = bp.Physics.BuildOnLayerCaps or {}, {}
        for _, l in LAYERS do if caps['LAYER_' .. l] then table.insert(out, l) end end
        if not out[1] then out = { 'Land' } end
        return out
    end
    if m == 'RULEUMT_Amphibious' then return { 'Land', 'Seabed' } end
    if m == 'RULEUMT_AmphibiousFloating' and has(bp, 'NAVAL') then return { 'Water', 'Land' } end
    if m == 'RULEUMT_Hover' or m == 'RULEUMT_AmphibiousFloating' then return { 'Land', 'Water' } end
    return { 'Land' }
end

-- FAF's unit view says how much a weapon does in what time (unitviewdetail.lua); vanilla's
-- fields mean the same. `one`: what one muzzle does, `shots` in `time` seconds.
local function promise(w, beam)
    local one = w.Damage or 0
    local span = round((w.BeamCollisionDelay or 0) * 10) + 1
    if beam and (w.BeamLifetime or 0) <= 0 then return { one = one, shots = 10 / span, time = 1, endless = true } end
    if beam then one = one * (1 + math.floor(round(w.BeamLifetime * 10) / span))
    else
        one = one * math.max(1, w.DoTPulses or 1) + (w.InitialDamage or 0)
        local p, deep = __blueprints[string.lower(w.ProjectileId or '')], 0
        while p and p.Physics and deep < 4 do
            one = one * math.max(1, p.Physics.Fragments or 1)
            p, deep = __blueprints[string.lower(p.Physics.FragmentId or '')], deep + 1
        end
    end
    local pause = math.max(0.1, round(10 / (w.RateOfFire or 1)) / 10)
    local charge, reload = beat(w.RackSalvoChargeTime or 0), beat(w.RackSalvoReloadTime or 0)
    local gap = beat(w.MuzzleSalvoDelay or 0) + beat(w.MuzzleChargeDelay or 0)
    local racks = w.RackBones or {}
    local n, shots, time, sub = table.getn(racks), 0, 0, 0
    for i, rack in racks do
        local muzzles = (w.MuzzleSalvoDelay or 0) == 0 and table.getn(rack.MuzzleBones or {}) or w.MuzzleSalvoSize or 1
        shots = shots + muzzles
        sub = sub + muzzles * gap
        if not w.RackFireTogether and i ~= n then
            time = time + (pause <= sub + charge and sub + charge + 0.1 or pause)
            sub = 0
        end
    end
    time = time + (pause <= sub + charge + reload and sub + charge + reload + 0.1 or pause)
    return { one = one, shots = shots, time = time }
end

-- Every weapon of a unit, and why one is not asked.
local function arms_of(id, bp)
    local out, seen = {}, {}
    for _, w in bp.Weapon or {} do
        local label = w.Label or '?'
        seen[label] = (seen[label] or 0) + 1
        local arm = { id = id, w = w, label = label, nth = seen[label], key = label .. (seen[label] > 1 and '#' .. seen[label] or ''), done = {} }
        local only = w.EnabledByEnhancement or ''
        arm.by = only ~= '' and only or nil
        if w.FireOnDeath or w.WeaponCategory == 'Death' or string.find(label, 'Death') then arm.why = 'at its death'
        elseif w.WeaponCategory == 'Kamikaze' then arm.why = 'blows itself up'
        elseif w.WeaponCategory == 'Teleport' or w.DummyWeapon then arm.why = 'a dummy'
        elseif (w.TargetType or 'RULEWTT_Unit') ~= 'RULEWTT_Unit' then arm.why = 'at missiles'
        elseif w.ManualFire then arm.why = 'by hand'
        elseif w.NukeWeapon then arm.why = 'nuclear'
        elseif (w.MaxRadius or 0) <= 1 then arm.why = 'no reach'
        elseif (w.Damage or 0) <= 0 then arm.why = 'no damage'
        elseif w.Damage < 1 then arm.why = 'a claw' end
        table.insert(out, arm)
    end
    return out
end

-- What the blueprints state that keeps a shot from its target by intent.
local function says(w, shot)
    local out = {}
    local function say(text) table.insert(out, text) end
    local p = shot and shot.Physics or {}
    if p.TrackTargetGround then say('TrackTargetGround') -- the script sends it to where the target was
    elseif p.TrackTarget and (p.TurnRate or 0) < 45 then say('TrackTarget with TurnRate ' .. (p.TurnRate or 0)) end
    if w.FixedSpreadRadius then say('FixedSpreadRadius ' .. w.FixedSpreadRadius) end
    if (w.MuzzleVelocityRandom or 0) > 0 then say('MuzzleVelocityRandom ' .. w.MuzzleVelocityRandom) end
    if w.NeedToComputeBombDrop then say('a bomb') end
    if (p.Fragments or 0) > 1 then say('Fragments ' .. p.Fragments) end
    if (w.BeamLifetime or p.InitialSpeed) and not w.Turreted then say('no turret') end
    if (w.TurretPitchRange or 180) < 45 then say('TurretPitch ' .. (w.TurretPitch or 0) .. ' +-' .. w.TurretPitchRange) end
    if (w.TurretYawRange or 180) < 45 or w.SlavedToBody then say('a narrow arc') end
    if w.WeaponUnpacks then say('WeaponUnpacks') end
    return table.concat(out, ', ')
end

local now
local function pay()
    for i = 1, 2 do
        ArmyBrains[i]:GiveResource('MASS', 1e7)
        ArmyBrains[i]:GiveResource('ENERGY', 1e8)
    end
end

-- Everything that comes off the target's health, and by whom.
local function listen(foe, tally)
    foe:SetMaxHealth(HEALTH)
    foe:SetHealth(foe, HEALTH)
    if foe.SetRegenRate then foe:SetRegenRate(0) end
    local shipped = foe.OnDamage
    foe.OnDamage = function(self, instigator, amount, ...)
        local before = self:GetHealth()
        shipped(self, instigator, amount, unpack(arg))
        if not alive(self) then return end
        local lost = before - self:GetHealth()
        if lost > 0 then self:SetHealth(self, HEALTH) end
        local to = now and now.tally == tally and now
        if not to then -- from a thread of its own, or from a fragment that was made behind our back
            local fired, like = {}, nil
            for _, one in tally.arms do
                if one.shots + one.casts > 0 then
                    table.insert(fired, one)
                    if not like and math.abs((one.w.Damage or 0) - amount) < 0.01 * amount + 0.01 then like = one end
                end
            end
            to = fired[1] and not fired[2] and fired[1] or like
        end
        if to then
            to.damage = to.damage + lost
            to.strikes = to.strikes + 1
        else
            tally.loose = tally.loose + lost
        end
    end
end

local function tag(shot, one)
    if not shot or type(shot) ~= 'table' or shot.RangeArm or not shot.BeenDestroyed or shot:BeenDestroyed() then return end
    shot.RangeArm = one
    table.insert(one.flying, shot)
    local shipped, tally = shot.OnImpact, one.tally
    if shipped then
        shot.OnImpact = function(self, kind, other)
            if one.tally ~= tally then return shipped(self, kind, other) end -- of an earlier scene
            one.ends[kind or '?'] = (one.ends[kind or '?'] or 0) + 1
            if other and other == one.tally.foe then one.hits = one.hits + 1 end
            local p, q = where(self), alive(one.tally.foe) and where(one.tally.foe)
            if q then
                one.off = one.off + VDist2(p[1], p[3], q[1], q[3])
                one.high = one.high + p[2] - q[2]
                one.landed = one.landed + 1
                if RANGE.trace then
                    LOG(string.format('RANGE end of shot|%s|%s|%d|%s|at %.1f %.1f %.1f|foe %.1f %.1f %.1f', one.id, one.key, GetGameTick(),
                        tostring(kind), p[1], p[2], p[3], q[1], q[2], q[3]))
                end
            end
            local was = now
            now = one
            shipped(self, kind, other)
            now = was
        end
    end
    for _, call in { 'CreateChildProjectile', 'CreateProjectile' } do
        local make = shot[call]
        if make then
            shot[call] = function(self, ...)
                local child = make(self, unpack(arg))
                tag(child, one)
                return child
            end
        end
    end
end

-- What a gun says of its target's place is a spot it aims at: one of its bones for that, or its middle.
-- Flak bursts at this height, and at the height of the feet that is too early.
local named, wrong = 0, {}
local function ask_place(gun, foe, one)
    local says, feet, bp = gun:GetCurrentTargetPos(), where(foe), foe:GetBlueprint()
    if not says or not alive(foe) or gun:GetCurrentTarget() ~= foe then return end
    local spots = {}
    for _, bone in bp.AI and bp.AI.TargetBones or {} do if foe:IsValidBone(bone) then table.insert(spots, foe:GetPosition(bone)) end end
    for _, y in { 0, bp.CollisionOffsetY or 0 } do
        table.insert(spots, { feet[1], feet[2] + (bp.SizeY or 1) / 2 + y, feet[3] })
    end
    local close, apart = 1e9, 1e9
    for _, spot in spots do
        close = math.min(close, VDist3(says, spot))
        apart = math.min(apart, VDist3(feet, spot))
    end
    if apart < 0.25 then return end -- it cannot be told from the feet
    named = named + 1
    if close > 0.2 then table.insert(wrong, one.id .. ':' .. one.key) end
end

-- The weapon objects of the unit, each by its arm; what they fire is counted.
local function arm_unit(u, tally, lead)
    local seen = {}
    for i = 1, u:GetWeaponCount() do
        local gun = u:GetWeapon(i)
        local label = gun:GetBlueprint().Label or '?'
        seen[label] = (seen[label] or 0) + 1
        local one
        for _, arm in tally.arms do if arm.label == label and arm.nth == seen[label] then one = arm end end
        if one then
            one.gun = gun
            if one ~= lead and RANGE.alone then gun:SetEnabled(false) end
            one.beam = gun.Beams and table.getn(gun.Beams) > 0
            local fire = gun.CreateProjectileAtMuzzle
            if fire then
                gun.CreateProjectileAtMuzzle = function(self, ...)
                    local made = table.getn(one.flying)
                    local shot = fire(self, unpack(arg))
                    if GATE and one.shots == 0 and one.tally.foe then ask_place(self, one.tally.foe, one) end
                    -- Vanilla's Lobo gives no shell back, and its Chrono Dampener has none: it stuns.
                    if shot or one.beam or table.getn(one.flying) > made then
                        one.shots = one.shots + 1
                        one.first = one.first or GetGameTick()
                    end
                    tag(shot, one)
                    if RANGE.trace and shot and shot.GetVelocity and not shot:BeenDestroyed() then
                        local x, y, z = shot:GetVelocity()
                        local p, q = where(shot), where(one.tally.foe)
                        LOG(string.format('RANGE shot|%s|%s|%d|from %.1f %.1f %.1f|by %.2f %.2f %.2f|foe %.1f %.1f %.1f', one.id, one.key, GetGameTick(),
                            p[1], p[2], p[3], x, y, z, q[1], q[2], q[3]))
                    end
                    return shot
                end
            end
            local make = gun.CreateProjectileForWeapon
            if make then
                gun.CreateProjectileForWeapon = function(self, ...)
                    local shot = make(self, unpack(arg))
                    tag(shot, one)
                    return shot
                end
            end
            for _, b in gun.Beams or {} do
                local beam = b.Beam or b
                local strike = beam.OnImpact
                if strike then
                    beam.OnImpact = function(self, kind, other)
                        one.casts = one.casts + 1
                        one.first = one.first or GetGameTick()
                        one.ends[kind or '?'] = (one.ends[kind or '?'] or 0) + 1
                        if other and other == tally.foe then one.hits = one.hits + 1 end
                        local was = now
                        now = one
                        strike(self, kind, other)
                        now = was
                    end
                end
            end
        elseif (gun:GetBlueprint().Damage or 0) < 1 and gun:GetBlueprint().MuzzleSpecial then
            gun:SetEnabled(false) -- a claw takes the target away from the others
        end
    end
end

-- Where the shooter and the target are for this pair of layers: x, z, and the way between.
local function places(from, layer, far)
    local wet = { Water = true, Sub = true, Seabed = true }
    local a, b = wet[from], wet[layer]
    if from == 'Air' or layer == 'Air' or (a and true or false) == (b and true or false) then
        local z = (a or b) and LANE_SEA or LANE_LAND
        return { WEST, z }, { WEST + far, z }, { 0, 1 }
    end
    local near = math.max(math.min(far / 2, 6), far - 440) -- both on the map
    if a then return { 500, SHORE + near }, { 500, SHORE + near - far }, { 1, 0 } end
    return { 500, SHORE - near }, { 500, SHORE - near + far }, { 1, 0 }
end

local function centre(w) -- the middle of where the gun can point, and how far to each side
    if (w.HeadingArcRange or 180) < 180 then return w.HeadingArcCenter or 0, w.HeadingArcRange end
    if w.Turreted and (w.TurretYawRange or 180) < 180 then return w.TurretYaw or 0, w.TurretYawRange end
    return 0, 180
end

local function name(t)
    local s = ''
    for k, n in t do s = s .. (s == '' and '' or ',') .. k .. '=' .. n end
    return s
end

local judge
local silent = {} -- who did not fire, for the log

local scene
scene = function(id, bp, arms, lead, from, layer, moves, toggle)
    pay()
    local w = lead.w
    local far = math.min(600, math.max((w.MinRadius or 0) * 1.1 + 1, w.MaxRadius * RANGE.at))
    local mobile = bp.Physics.MotionType and bp.Physics.MotionType ~= 'RULEUMT_None' and not (bp.Physics.MotionType == 'RULEUMT_Air')
    if RANGE.drives and not mobile then return end
    if RANGE.slope > 0 and (layer ~= 'Land' or from ~= 'Land' and from ~= 'Air' or far > 90) then return end
    local here, there, along = places(from, layer, far)
    local tally = { arms = arms, loose = 0 }
    for _, one in arms do
        one.tally, one.shots, one.casts, one.hits, one.damage, one.strikes, one.off, one.high, one.landed, one.flying = tally, 0, 0, 0, 0, 0, 0, 0, 0, {}
        one.first, one.ends, one.gun, one.beam = nil, {}, nil, nil
    end
    local way = math.atan2(there[1] - here[1], there[2] - here[2])
    local flies = bp.Physics.MotionType == 'RULEUMT_Air'
    local yaw = way - centre(w) * math.pi / 180
    local start = here
    -- What hovers and shoots at planes keeps its distance, with its weapon's side to them.
    local holds = flies and layer == 'Air' and not (bp.Air and bp.Air.Winged)
    if flies and not holds then start = { there[1] - math.max(far, 80), there[2] } yaw = way end
    local ground = from == 'Seabed' and GetTerrainHeight(start[1], start[2]) or GetSurfaceHeight(start[1], start[2])
    -- What flies starts at its own height above the surface. Ours starts it above the sea floor.
    local function aloft(unit)
        local p, high = where(unit), unit:GetBlueprint().Physics.Elevation or 18
        unit:SetPosition({ p[1], GetSurfaceHeight(p[1], p[3]) + high, p[3] }, true)
    end
    local u = CreateUnitHPR(id, 'ARMY_1', start[1], ground, start[2], 0, yaw, 0)
    if not u then return LOG('RANGE none|' .. id) end
    if flies then aloft(u) end
    u:SetCanTakeDamage(false)
    u:SetCanBeKilled(false)
    if u.SetFireState then u:SetFireState(0) end
    local foe_id = foe_for(w, layer, moves)
    local foe = CreateUnitHPR(foe_id, 'ARMY_2', there[1], (layer == 'Seabed' and GetTerrainHeight or GetSurfaceHeight)(there[1], there[2]), there[2], 0, way + math.pi / 2, 0)
    if layer == 'Air' then aloft(foe) end
    tally.foe = foe
    foe:SetFireState(1)
    for i = 1, foe:GetWeaponCount() do foe:GetWeapon(i):SetEnabled(false) end
    foe:SetCanBeKilled(false)
    foe:SetCanTakeDamage(true)
    local before
    listen(foe, tally)
    if lead.by then -- with what it needs first
        local function put(name)
            local e = bp.Enhancements and bp.Enhancements[name]
            if not e or u:HasEnhancement(name) then return end
            if e.Prerequisite then put(e.Prerequisite) end
            u:CreateEnhancement(name)
        end
        put(lead.by)
    end
    if toggle then u:SetScriptBit('RULEUTC_WeaponToggle', not u:GetScriptBit('RULEUTC_WeaponToggle')) end
    arm_unit(u, tally, lead)
    if lead.label == 'AutoOverCharge' and u.SetAutoOvercharge then u:SetAutoOvercharge(true) end
    local function steady()
        for _, one in arms do if one.gun and RANGE.steady then one.gun:SetFiringRandomness(0) end end
    end
    local function sink(one, layer)
        if layer == 'Sub' and one:GetCurrentLayer() == 'Water' then IssueDive({ one })
        elseif layer == 'Water' and one:GetCurrentLayer() == 'Sub' then IssueDive({ one }) end
    end
    sink(u, from)
    sink(foe, layer)
    WaitTicks(2)
    -- It goes to and fro, six seconds each way from the middle, and never out of reach.
    local pace = __blueprints[foe_id]
    pace = layer == 'Air' and pace.Air.MaxAirspeed or pace.Physics.MaxSpeed
    local reach = flies and not holds and pace * 15 or math.max(6, math.min(pace * 6, math.sqrt(math.max(0, w.MaxRadius * w.MaxRadius * 0.95 - far * far))))
    local turns = 1
    local side = 1
    if not moves and layer ~= 'Air' then foe:SetImmobile(true) end
    local begun, limit = GetGameTick(), RANGE.ticks
    local first
    local steps, travelled, busy, last = 0, 0, 0, nil
    while true do
        WaitTicks(1)
        local tick = GetGameTick() - begun
        if not alive(u) or not alive(foe) then break end
        if math.mod(tick, 50) == 1 then
            pay()
            steady()
            if u.SetFuelRatio and flies then u:SetFuelRatio(1) end
            if w.CountedProjectile then u:GiveTacticalSiloAmmo(1) end
        end
        if flies and math.mod(tick, 5) == 1 and table.getn(u:GetCommandQueue()) == 0 then
            if holds then IssueMove({ u }, at(here[1], here[2])) else IssueAttack({ u }, foe) end
        end
        if RANGE.drives and table.getn(u:GetCommandQueue()) == 0 then -- across the way to the target, it turns its side to it
            IssueMove({ u }, at(here[1] + turns * along[1] * reach / 2, here[2] + turns * along[2] * reach / 2))
            turns = -turns
        end
        if moves and table.getn(foe:GetCommandQueue()) < 2 then
            IssueMove({ foe }, at(there[1] + side * along[1] * reach, there[2] + side * along[2] * reach))
            side = -side
        elseif not moves and layer == 'Air' and table.getn(foe:GetCommandQueue()) == 0 then
            IssueMove({ foe }, at(there[1], there[2])) -- without an order it lands
        end
        local p = where(foe)
        if last then travelled = travelled + VDist2(p[1], p[3], last[1], last[3]) end
        last = { p[1], p[2], p[3] }
        steps = steps + 1
        if alive(u) and u:IsUnitState('Busy') then busy = busy + 1 end
        for _, one in arms do if one.first and not first and one == lead then first = tick end end
        if first and tick >= first + limit then break end
        if not first and tick >= (flies and 700 or 450) then break end
    end
    local ended, again = GetGameTick(), {}
    if GATE and not first then table.insert(silent, id .. ':' .. lead.key .. ' at ' .. layer) end
    -- What is still in the air counts as well.
    for i = 1, u:GetWeaponCount() do if alive(u) then u:GetWeapon(i):SetEnabled(false) end end
    for _ = 1, 400 do
        local open = false
        for _, one in arms do for _, shot in one.flying do if not shot:BeenDestroyed() then open = true end end end
        if not open or not alive(foe) then break end
        WaitTicks(1)
    end
    local pulses = 0
    for _, one in arms do if one.shots > 0 then pulses = math.max(pulses, (one.w.DoTTime or 0) * 10 + 2) end end
    if pulses > 2 then WaitTicks(pulses) end
    for _, one in arms do
        local c, side = centre(one.w)
        local turn = math.abs(math.mod((way - yaw) * 180 / math.pi - c + 540, 360) - 180)
        local close = moves and math.sqrt(far * far + (flies and 0 or reach * reach)) or far
        local fits = one == lead or (one.w.MaxRadius * 0.97 >= close and one.w.MaxRadius * (RANGE.at - 0.2) <= far and one.w.MaxRadius * (RANGE.at + 0.2) >= far and (one.w.MinRadius or 0) < far and (flies or turn <= side - 5))
        if fits and one.gun and (one == lead or one.first) then
            one.done[from .. layer .. (moves and 'm' or 's') .. (toggle and 't' or '')] = true
            -- FAF's sniper rifle: one gun takes on the values of the other.
            local now = one.gun.Blueprint and one.gun.Blueprint.Damage and one.gun.Blueprint or one.w
            local p, shot = promise(now, one.beam), __blueprints[string.lower(now.ProjectileId or '')]
            local carried = (one.beam and p.endless and one.casts or one.shots) * p.one
            if GATE and carried > 0 and not judge(one, layer, toggle, one.damage / carried, says(now, shot)) then table.insert(again, one) end
            local span = one.first and math.max(0, ended - one.first) / 10 or 0
            LOG(string.format('RANGE row|%s|%s|%s|%s|%s|%s|%s|%.1f|%.1f|%d|%.1f|%d|%d|%.1f|%.2f|%.1f|%.2f|%.2f|%s|%s|%.1f|%.2f|%.2f|%.2f|%.1f|%.1f|%.2f|%s',
                id, one.key, one.w.WeaponCategory or '?', from, layer, moves and 'crosses' or 'stands', (toggle and 'toggled ' or '') .. (one.by or ''),
                one.w.MaxRadius, far, one.shots, one.first and p.shots * span / p.time or 0, one.casts, one.hits, one.damage, p.one, span,
                one.landed > 0 and one.off / one.landed or -1, one.landed > 0 and one.high / one.landed or 0, name(one.ends) == '' and '-' or name(one.ends),
                one.beam and (p.endless and 'endless' or 'beam') or 'shot', tally.loose, travelled / math.max(1, steps) * 10, first and first / 10 or -1,
                now.FiringRandomness or 0, now.MuzzleVelocity or 0, now.DamageRadius or 0, busy / math.max(1, steps), says(now, shot)))
        end
    end
    if alive(u) then u:Destroy() end
    if alive(foe) then foe:Destroy() end
    WaitTicks(2)
    local at = RANGE.at
    for _, one in again do
        RANGE.at = CLOSER
        scene(id, bp, { one }, one, from, layer, moves, toggle)
        RANGE.at = at
    end
end

local function reaches(w, from, layer)
    local caps = (w.FireTargetLayerCapsTable or {})[from]
    if type(caps) ~= 'string' or not string.find(caps, layer) then return false end
    -- The sea floor only for who does not shoot at land: a torpedo.
    if layer == 'Seabed' and string.find(caps, 'Land') then return false end
    return foe_for(w, layer, false) and foe_for(w, layer, true) and true or false
end

-- The test: at least half of what the shots carry comes off a target that stands there. Flak
-- has to burst where it is aimed, also at the end of its reach. Some others do not get that far
-- by intent (FAF's drlk001: its script lets the darts sink), and may do it closer by. And its
-- darts come down before the low hull of a ship from any distance: only scatter lifts some onto
-- it.
local SINKS = { ['drlk001:GroundGun at Water'] = true }
local KINDS = { 'shots', 'flak shells', 'beams', 'bombs', 'torpedoes and depth charges' }
local asked, short = {}, {}
for _, kind in KINDS do asked[kind], short[kind] = 0, {} end
judge = function(one, layer, toggle, share, fields)
    -- These come down over an area, and the target is one point in it.
    if string.find(fields, 'FixedSpreadRadius') or string.find(fields, 'Fragments') or string.find(fields, 'MuzzleVelocityRandom') then return true end
    local least = 0.5
    -- The script sends these to a place near the target, and the Czar's beam points straight down.
    if string.find(fields, 'TrackTargetGround') or one.beam and string.find(fields, 'no turret') then least = 0.1 end
    local kind = one.beam and 'beams' or one.w.NeedToComputeBombDrop and 'bombs' or one.w.DetonatesAtTargetHeight and 'flak shells'
        or (layer == 'Sub' or layer == 'Seabed') and 'torpedoes and depth charges' or 'shots'
    if share < least and RANGE.at > CLOSER and kind ~= 'flak shells' then return false end
    local what = one.id .. ':' .. one.key .. ' at ' .. layer
    if SINKS[what] then return true end
    asked[kind] = asked[kind] + 1
    if share < least then table.insert(short[kind], string.format('%s%s %.2f', what, toggle and ' toggled' or '', share)) end
    return true
end

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if EntityCategoryContains(categories.COMMAND, u) then
            u:SetDoNotTarget(true)
            u:SetCanTakeDamage(false)
            u:SetFireState(1)
        else u:Destroy() end
    end
    FlattenMapRect(4, 4, 1016, SHORE - 4, sea + 0.3)
    FlattenMapRect(4, SHORE, 1016, 1020 - SHORE, sea - 16)
    if RANGE.slope > 0 then -- level where the shooter is, and up from there
        for x = WEST + 4, WEST + 134 do FlattenMapRect(x, 200, 1, 200, sea + 0.3 + (x - WEST - 4) * RANGE.slope) end
        FlattenMapRect(WEST + 135, 200, 200, 200, sea + 0.3 + 131 * RANGE.slope)
    end
    WaitTicks(2)
    for _, p in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) or {} do if IsProp(p) then p:Destroy() end end
    for i = 1, 2 do
        ArmyBrains[i]:GiveStorage('MASS', 1e8)
        ArmyBrains[i]:GiveStorage('ENERGY', 1e9)
    end
    SetArmyUnitCap(1, 1000)
    gate.watch(512, 512, 760)
    -- FAF's Harms puts another unit in its place when it is finished.
    local function finished(id)
        local wet = (__blueprints[id].Physics.BuildOnLayerCaps or {}).LAYER_Water
        local z = wet and LANE_SEA or LANE_LAND
        local u = CreateUnitHPR(id, 'ARMY_1', WEST, GetSurfaceHeight(WEST, z), z, 0, 0, 0)
        WaitTicks(3)
        if alive(u) then u:Destroy() end
        local is = id
        for _, other in GetUnitsInRect(Rect(WEST - 5, z - 5, WEST + 5, z + 5)) or {} do
            if alive(other) and other ~= u and not alive(u) and is == id and not EntityCategoryContains(categories.COMMAND, other) then
                is = other:GetUnitId()
            end
            if other ~= u then other:Destroy() end
        end
        WaitTicks(1)
        return is
    end
    local ids, count = buildable(), 0
    for n, id in ids do
        if (RANGE.only and RANGE.only[id]) or (not RANGE.only and math.mod(n, RANGE.of) == RANGE.shard) then
            if table.getn(arms_of(id, __blueprints[id])) > 0 and __blueprints[id].Physics.MotionType == 'RULEUMT_None' then id = finished(id) end
            local bp = __blueprints[id]
            local arms = arms_of(id, bp)
            for _, arm in arms do
                if arm.why then LOG('RANGE not|' .. id .. '|' .. arm.key .. '|' .. (arm.w.WeaponCategory or '?') .. '|' .. arm.why) end
            end
            local live = {}
            for _, arm in arms do if not arm.why then table.insert(live, arm) end end
            local toggles = bp.General and bp.General.ToggleCaps and bp.General.ToggleCaps.RULEUTC_WeaponToggle and { false, true } or { false }
            for _, arm in live do
                local from
                for _, l in stands(bp) do
                    for _, layer in LAYERS do if not from and reaches(arm.w, l, layer) then from = l end end
                end
                if not from then LOG('RANGE not|' .. id .. '|' .. arm.key .. '|' .. (arm.w.WeaponCategory or '?') .. '|nothing it may shoot at') end
                for _, toggle in toggles do
                    for _, layer in LAYERS do
                        if from and reaches(arm.w, from, layer) then
                            for _, moves in RANGE.crosses and { false, true } or { false } do
                                if not arm.done[from .. layer .. (moves and 'm' or 's') .. (toggle and 't' or '')] then
                                    scene(id, bp, live, arm, from, layer, moves, toggle)
                                    count = count + 1
                                end
                            end
                        end
                    end
                end
            end
        end
    end
    LOG('RANGE finished|' .. count)
    if GATE then
        LOG('RANGE silent|' .. table.concat(silent, ' '))
        for _, kind in KINDS do
            local n, bad = asked[kind], table.getn(short[kind])
            gate.row(n > 0 and bad == 0, n - bad .. ' of ' .. n .. ' ' .. kind .. ' bring what they carry to a target that stands'
                .. (bad > 0 and '; not: ' .. table.concat(short[kind], ', ') or ''))
        end
        local bad = table.getn(wrong)
        gate.row(named > 50 and bad == 0, named - bad .. ' of ' .. named .. ' guns name a spot on their target as its place, and not its feet'
            .. (bad > 0 and '; not: ' .. table.concat(wrong, ' ', 1, math.min(bad, 8)) or ''))
    else gate.row(true, count .. ' scenes') end
    gate.done()
end)
