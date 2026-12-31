-- Every unit a player can build, in both games. Each is made finished, is switched, moves,
-- shoots, is enhanced or upgraded where it can be, and is killed; and once more it is built the
-- way a player gets it. No script may raise on the way.
-- They stand side by side, on a field made level and a field made into a sea. What the engine
-- logs of the scripts' errors is asked for after each batch; an error that names no unit is
-- found again by doing that batch one by one.
-- A gun counts when it shoots at what comes to the side it looks to. One that is given its
-- target after all is named in the log. The seven that build under way are in carried_factory.
-- No builder is asked for 38 units of each game: the four commanders, and what is only upgraded
-- to. The log has their names.
gate.want = 10
gate.ticks = 200000

local CELL, ROWS, COLUMNS = 40, 4, 5
local BATCH = ROWS * COLUMNS
local function level(x, z) return GetTerrainHeight(x, z) end
local function at(x, z) return { x, GetSurfaceHeight(x, z), z } end
local function alive(u) return u and not u:BeenDestroyed() and not u:IsDead() end
local function within(ticks, test)
    for tick = 0, ticks do
        if test() then return tick end
        WaitTicks(1)
    end
end

-- A call that does not wait. An error in it is the finding, not the end of this script.
local function safely(name, u, ...)
    local ok, why = pcall(u[name], u, unpack(arg))
    if not ok then WARN(u:GetUnitId() .. ':' .. name .. ' raised ' .. tostring(why)) end
end

-- What a player can build: from the commanders on, whatever a builder's categories
-- name, with all that enhancements add.
local function buildable()
    local by, seen, todo = {}, {}, {}
    local function found(id, builder)
        if not __blueprints[id] then return end
        if not seen[id] then
            seen[id] = true
            table.insert(todo, id)
        end
        if builder then
            by[id] = by[id] or {}
            table.insert(by[id], builder)
        end
    end
    for _, id in { 'uel0001', 'url0001', 'ual0001', 'xsl0001' } do found(id) end
    while todo[1] do
        local builder = table.remove(todo)
        local bp = __blueprints[builder]
        local texts = {}
        local function add(text)
            if type(text) == 'table' then for _, one in text do add(one) end
            elseif type(text) == 'string' then table.insert(texts, text) end
        end
        if bp.Economy then add(bp.Economy.BuildableCategory) end
        for _, e in bp.Enhancements or {} do
            if type(e) == 'table' then add(e.BuildableCategoryAdds) end
        end
        for _, text in texts do
            for _, id in EntityCategoryGetUnitList(ParseEntityCategory(text)) or {} do found(id, builder) end
        end
    end
    local ids = {}
    for id in seen do table.insert(ids, id) end
    table.sort(ids)
    return ids, by
end

local function has(bp, category)
    for _, c in bp.Categories or {} do if c == category then return true end end
    return false
end
local function moves(bp)
    return bp.Physics.MotionType ~= 'RULEUMT_None' and ((bp.Physics.MaxSpeed or 0) > 0 or (bp.Air and (bp.Air.MaxAirspeed or 0) > 0))
end
-- Does it belong on the water?
local guns, reaches
local function wet(bp)
    if bp.Physics.MotionType == 'RULEUMT_Air' then
        local dry = true -- without a gun it is all the same
        for i, w in guns(bp) do
            if i == 1 then dry = false end
            if reaches(w, bp, 'Land') or reaches(w, bp, 'Air') then dry = true end
        end
        return not dry
    end
    if bp.Physics.MotionType == 'RULEUMT_None' then
        local caps = bp.Physics.BuildOnLayerCaps or {}
        return not caps.LAYER_Land and (caps.LAYER_Water or caps.LAYER_Seabed or caps.LAYER_Sub) and true or false
    end
    -- Vanilla's sonar platform is a ship that no category calls one.
    return has(bp, 'NAVAL') or bp.Physics.MotionType == 'RULEUMT_Water' or bp.Physics.MotionType == 'RULEUMT_SurfacingSub'
end

local brain
local function pay()
    brain:GiveResource('MASS', 1e7)
    brain:GiveResource('ENERGY', 1e8)
end

-- A field for one batch, dry or wet, without a tree on it.
local fields = {}
local function field(sea)
    local w, d = CELL * COLUMNS, CELL * ROWS
    local sea_level
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea_level = GetSurfaceHeight(x, z) end
        end
    end
    for z = 60, 960 - d, 20 do
        for x = 60, 960 - w, 20 do
            local free = table.getn(GetUnitsInRect(Rect(x - 20, z - 20, x + w + 20, z + d + 20)) or {}) == 0
            for _, other in fields do
                if x < other.x + w + 60 and other.x < x + w + 60 and z < other.z + d + 60 and other.z < z + d + 60 then free = false end
            end
            if free then
                FlattenMapRect(x - 10, z - 10, w + 20, d + 20, sea_level + (sea and -15 or 3))
                local made = { x = x, z = z, w = w, d = d }
                table.insert(fields, made)
                return made
            end
        end
    end
    error('no field')
end
local function clear(f)
    local rect = Rect(f.x - 25, f.z - 25, f.x + f.w + 25, f.z + f.d + 25)
    for _, u in GetUnitsInRect(rect) or {} do if not u:BeenDestroyed() then u:Destroy() end end
    WaitTicks(2)
    for _, prop in GetReclaimablesInRect(rect) or {} do if IsProp(prop) then prop:Destroy() end end
end
local function cell(f, i)
    local row = math.floor((i - 1) / COLUMNS)
    return f.x + CELL * (math.mod(i - 1, COLUMNS) + 0.5), f.z + CELL * (row + 0.5)
end
local function place(id, x, z, army)
    return CreateUnitHPR(id, army or 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function deposit(bp, x, z)
    if has(bp, 'MASSEXTRACTION') then CreateResourceDeposit('Mass', x, level(x, z), z, 1)
    elseif has(bp, 'HYDROCARBON') then CreateResourceDeposit('Hydrocarbon', x, level(x, z), z, 3) end
end

local SWITCHES = { 'RULEUTC_ShieldToggle', 'RULEUTC_WeaponToggle', 'RULEUTC_JammingToggle', 'RULEUTC_IntelToggle',
    'RULEUTC_ProductionToggle', 'RULEUTC_StealthToggle', 'RULEUTC_GenericToggle', 'RULEUTC_SpecialToggle', 'RULEUTC_CloakToggle' }

-- What was asked of whom, and who did it.
local asked, did = {}, {}
local function ask(what, id) asked[what][id] = true end
local function done(what, id) did[what][id] = true end
for _, what in { 'made', 'switched', 'moved', 'shot', 'enhanced', 'upgraded', 'died', 'built' } do asked[what], did[what] = {}, {} end
local function result(what, text)
    local n, all, missing = 0, 0, {}
    for id in asked[what] do
        all = all + 1
        if did[what][id] then n = n + 1 else table.insert(missing, id) end
    end
    table.sort(missing)
    gate.row(all > 0 and n == all, n .. ' of ' .. all .. ' ' .. text .. (missing[1] and '; not: ' .. table.concat(missing, ' ') or ''))
end

local kinds = {} -- of the guns, for the log
-- The guns that shoot by themselves at something that stands there.
guns = function(bp)
    local out = {}
    for i, w in bp.Weapon or {} do
        if (w.MaxRadius or 0) > 5 and (w.Damage or 0) > 0 and not w.FireOnDeath and not w.ManualFire and not w.DummyWeapon
            and not w.EnabledByEnhancement and not w.CountedProjectile and w.Label ~= 'DeathWeapon' and w.Label ~= 'DeathImpact'
            and w.WeaponCategory ~= 'Death' and w.WeaponCategory ~= 'Kamikaze' and w.WeaponCategory ~= 'Defense'
            and (w.TargetType or 'RULEWTT_Unit') == 'RULEWTT_Unit' then table.insert(out, w) end
    end
    return out
end
reaches = function(w, bp, layer)
    for from, to in w.FireTargetLayerCapsTable or {} do
        if type(to) == 'string' and string.find(to, layer) then return true end
    end
    return false
end

-- Every weapon of a unit by a name of its own: two of one label do not vouch for each
-- other. `why` says why one is not asked at all.
local helped, reason = {}, {}
local function arms(id, bp)
    local out, seen = {}, {}
    for _, w in bp.Weapon or {} do
        local label = w.Label or '?'
        seen[label] = (seen[label] or 0) + 1
        local why
        if w.FireOnDeath or w.WeaponCategory == 'Death' or label == 'DeathWeapon' or label == 'DeathImpact' then why = 'goes off at its death'
        elseif w.WeaponCategory == 'Kamikaze' then why = 'blows itself up'
        elseif w.DummyWeapon then why = 'is a dummy'
        elseif (w.MaxRadius or 0) <= 5 then why = 'has no reach'
        elseif w.ManualFire and not w.CountedProjectile then why = 'is fired by hand'
        elseif (w.Damage or 0) <= 0 and not w.NukeWeapon and w.TargetType ~= 'RULEWTT_Projectile' then why = 'does no damage' end
        local only = w.EnabledByEnhancement or ''
        local arm = { w = w, label = label, why = why, by = only ~= '' and only or nil,
            key = id .. ':' .. label .. (seen[label] > 1 and '#' .. seen[label] or ''), nth = seen[label] }
        if w.TargetType == 'RULEWTT_Projectile' then arm.against = w.TargetRestrictOnlyAllow or '' end
        kinds[arm.key] = w.WeaponCategory or '?'
        reason[arm.key] = why or arm.by and 'needs ' .. arm.by or 'found nothing it can hit'
        table.insert(out, arm)
    end
    return out
end

-- Every gun is asked on each layer the unit can be on: a ship's anti-air says nothing
-- of its torpedoes. `by` is the enhancement that has just been put on, if that is why.
local function shoot(u, id, bp, targets, x, z, by)
    local all, mine = arms(id, bp), {}
    for _, arm in all do -- and with each enhancement who was not asked yet: not all say what they need
        if not arm.why and (arm.by == by or not arm.by and not asked.shot[arm.key]) then table.insert(mine, arm) end
    end
    local function shot(arm) return did.shot[arm.key] or not alive(u) end
    if not u.EveryUnitListens then
        u.EveryUnitListens = true
        local seen = {}
        for i = 1, u:GetWeaponCount() do
            local gun = u:GetWeapon(i)
            local label = gun:GetBlueprint().Label or '?'
            seen[label] = (seen[label] or 0) + 1
            local own
            for _, arm in all do if arm.label == label and arm.nth == seen[label] then own = arm end end
            if own then own.gun = gun end
            local calls = { 'CreateProjectileAtMuzzle', 'PlayFxBeamStart' }
            if not gun[calls[1]] and not gun[calls[2]] then calls = { 'OnFire' } end -- FAF's tractor claws
            for _, call in calls do
                local shipped = gun[call]
                if shipped then
                    gun[call] = function(self, a, b, c)
                        local arm = own
                        -- FAF's sniper gives its main gun the values of the other one.
                        local now = self.Blueprint and self.Blueprint.Label
                        if now and now ~= label then
                            for _, other in all do if other.label == now then arm = other end end
                        end
                        if arm and not did.shot[arm.key] then
                            ask('shot', arm.key) -- some are quicker than the question
                            did.shot[arm.key] = helped[arm.key] == 'silent' and 'silent' or helped[arm.key] and 'helped' or 'by itself'
                        end
                        return shipped(self, a, b, c)
                    end
                end
            end
        end
        u.EveryUnitArms = all
    end
    for _, arm in mine do -- the guns are found once
        for _, known in u.EveryUnitArms do if known.key == arm.key then arm.gun = known.gun end end
    end
    local function beyond(w) -- a place it can shoot at, further than its least range
        local far = math.max((w.MinRadius or 0) * 1.15, math.min(w.MaxRadius * 0.9, 60))
        return at(math.max(20, math.min(1000, x + (x < 512 and far or -far))), z)
    end
    for _, arm in mine do -- a missile that is ordered
        local w = arm.w
        if w.CountedProjectile and not arm.against and alive(u) then
            if w.NukeWeapon and u:TestCommandCaps('RULEUCC_Nuke') then
                ask('shot', arm.key)
                u:GiveNukeSiloAmmo(1)
                IssueNuke({ u }, beyond(w))
                within(250, function() return shot(arm) end)
            elseif u:TestCommandCaps('RULEUCC_Tactical') then
                ask('shot', arm.key)
                u:GiveTacticalSiloAmmo(2)
                IssueTactical({ u }, beyond(w))
                within(200, function() return shot(arm) end)
            end
            if alive(u) then IssueClearCommands({ u }) end
        end
    end
    local function may(w, unit) -- the categories it is held to
        local only, never = w.TargetRestrictOnlyAllow or '', w.TargetRestrictDisallow or ''
        return (only == '' or EntityCategoryContains(ParseEntityCategory(only), unit))
            and not (never ~= '' and EntityCategoryContains(ParseEntityCategory(never), unit))
    end
    -- Where a gun can turn to: its arc's middle, and the other side after a while. On the
    -- field: a unit whose gun is switched off yet runs after the target, and beyond the
    -- field the ground lies as it did, 16 lower in one place, where no gun can point.
    local function round(w, tick)
        local p = u:GetPosition()
        local far = math.min(16, w.MaxRadius * 0.6)
        local way = u:GetHeading() + (math.mod(tick, 400) < 200 and 1 or -1) * (w.HeadingArcCenter or 0) * math.pi / 180
        local dx, dz = far * math.sin(way), far * math.cos(way)
        for _, f in fields do
            if x > f.x and x < f.x + f.w and z > f.z and z < f.z + f.d then
                if p[1] + dx < f.x or p[1] + dx > f.x + f.w then dx = -dx end
                if p[3] + dz < f.z or p[3] + dz > f.z + f.d then dz = -dz end
            end
        end
        return at(p[1] + dx, p[3] + dz)
    end
    local function all_layers()
        local layer = u:GetCurrentLayer()
        local open = {}
        for _, arm in mine do
            local w = arm.w
            local caps = not arm.against and not w.CountedProjectile and (w.FireTargetLayerCapsTable or {})[layer]
            for _, target in targets do
                if not shot(arm) and type(caps) == 'string' and string.find(caps, target.layer) and alive(target.unit)
                    and may(w, target.unit) then
                    ask('shot', arm.key)
                    table.insert(open, { arm = arm, w = w, target = target, near = (w.MinRadius or 0) <= 12 })
                    break
                end
            end
        end
        -- Together, as the unit does it by itself.
        for _, target in targets do
            local some = false
            for _, one in open do if one.target == target and one.near then some = true end end
            if some and alive(u) then
                IssueAttack({ u }, target.unit)
                within(300, function()
                    for _, one in open do if one.target == target and one.near and not shot(one.arm) then return false end end
                    return true
                end)
                if alive(u) then IssueClearCommands({ u }) end
            end
        end
        -- A plane flies up and down beside the unit, where it would turn alone by chance.
        local function fly_by(plane, middle)
            local way = u:GetHeading()
            local dx, dz = 12 * math.sin(way), 12 * math.cos(way)
            IssueClearCommands({ plane })
            Warp(plane, { middle[1], middle[2] + 18, middle[3] })
            IssuePatrol({ plane }, at(middle[1] + dx, middle[3] + dz))
            IssuePatrol({ plane }, at(middle[1] - dx, middle[3] - dz))
        end
        -- Who has not had his turn has the target to himself, and is given it in the end.
        for _, one in open do
            if not shot(one.arm) then
                local spare
                if one.target.unit.Tractored then -- by the other claw of FAF's Colossus. Since 3841 nobody can aim at it then.
                    spare = CreateUnitHPR(one.target.unit:GetUnitId(), 'ARMY_2', x + 14, GetSurfaceHeight(x + 14, z - 6), z - 6, 0, 0, 0)
                    spare:SetCanTakeDamage(false)
                    spare:SetCanBeKilled(false)
                    spare:SetFireState(1)
                    one.target = { unit = spare, layer = one.target.layer }
                end
                local function planes(here)
                    for _, target in targets do
                        if target.layer == 'Air' and alive(target.unit) then
                            if here then fly_by(target.unit, at(x + 12, z))
                            else
                                local p = at(x, z < 512 and z + 300 or z - 300)
                                IssueClearCommands({ target.unit })
                                Warp(target.unit, { p[1], p[2] + 18, p[3] })
                            end
                        end
                    end
                end
                planes(one.target.layer == 'Air') -- some do not shoot at the ground while there is one
                if one.near then IssueAttack({ u }, one.target.unit) else IssueAttack({ u }, beyond(one.w)) end
                local start = GetGameTick()
                within(1300, function()
                    local tick = GetGameTick() - start
                    if alive(u) and one.near and math.mod(tick, 200) == 20 then
                        if one.target.layer ~= 'Air' then Warp(one.target.unit, round(one.w, tick))
                        elseif (one.w.HeadingArcCenter or 0) ~= 0 then fly_by(one.target.unit, round(one.w, tick)) end
                    end
                    -- FAF's drlk001 has its ground gun off while it has a plane for a target,
                    -- and leaves it off when it loses that while it reloads. It takes another
                    -- plane that comes and goes.
                    if alive(u) and one.target.layer ~= 'Air' then
                        if math.mod(tick, 200) == 110 then planes(true) end
                        if math.mod(tick, 200) == 150 then planes(false) end
                    end
                    if alive(u) and tick >= 800 and math.mod(tick, 20) == 0 and one.arm.gun then
                        helped[one.arm.key] = true
                        if one.near then one.arm.gun:SetTargetEntity(one.target.unit)
                        else one.arm.gun:SetTargetGround(beyond(one.w)) end
                    end
                    return shot(one.arm)
                end)
                if not did.shot[one.arm.key] then helped[one.arm.key] = nil end -- it may be behind a switch
                if alive(u) then IssueClearCommands({ u }) end
                if spare and not spare:BeenDestroyed() then spare:Destroy() end
            end
        end
    end
    -- What shoots at shots: somebody shoots at it, or a missile passes by.
    local function defences(last)
        for _, what in { 'TORPEDO', 'TACTICAL', 'STRATEGIC' } do
            local some = {}
            local layer = u:GetCurrentLayer()
            for _, arm in mine do
                if arm.against and string.find(arm.against, what) and not shot(arm)
                    and (arm.w.FireTargetLayerCapsTable or {})[layer] then table.insert(some, arm) end
            end
            local afloat = GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) + 1
            if some[1] and (what ~= 'TORPEDO' or afloat) then
                local foe = place(what == 'TORPEDO' and 'ues0203' or what == 'TACTICAL' and (afloat and 'ues0202' or 'uel0111') or afloat and 'ues0304' or 'ueb2305',
                    x + 14, z + 13, 'ARMY_2')
                foe:SetCanTakeDamage(false)
                foe:SetCanBeKilled(false)
                for _, arm in some do ask('shot', arm.key) end
                if what == 'STRATEGIC' then
                    u:GiveNukeSiloAmmo(3)
                    u:GiveTacticalSiloAmmo(3)
                end
                WaitTicks(20)
                local rockets = {}
                if what == 'TORPEDO' then IssueAttack({ foe }, u)
                else IssueAttack({ foe }, at(x - 1, z - 1)) end
                local start = GetGameTick()
                within(last and 1700 or 1000, function()
                    local tick = GetGameTick() - start
                    if tick == 1000 then
                        -- The original keeps a unit busy while a salvo runs, and who is busy picks no
                        -- missile (exe 0x005deb1b). One whose salvos never pause has them silent now. So has one
                        -- with several guns against the same shots those that have had their turn, or the last of
                        -- FAF's xas0306, which has four alike, may wait for ever.
                        for _, arm in all do
                            local over = not arm.against or did.shot[arm.key]
                            local gun = over and u.EveryUnitArms and arm.gun
                            for _, known in u.EveryUnitArms do if known.key == arm.key and over then gun = known.gun end end
                            if gun and alive(u) then gun:SetEnabled(false) end
                        end
                        for _, arm in some do if not shot(arm) then helped[arm.key] = 'silent' end end
                    end
                    if tick == 500 and what ~= 'STRATEGIC' and alive(foe) then -- some look to one side
                        IssueClearCommands({ foe })
                        Warp(foe, at(x - 14, z - 13))
                        IssueAttack({ foe }, what == 'TORPEDO' and u or at(x + 1, z + 1))
                    end
                    if what ~= 'TORPEDO' and math.mod(tick, 100) == 60 and alive(foe) then -- one that is let go by hand
                        for i = 1, foe:GetWeaponCount() do
                            local gun = foe:GetWeapon(i)
                            local w = gun:GetBlueprint()
                            local bone = w.RackBones and w.RackBones[1] and w.RackBones[1].MuzzleBones[1]
                            local mine = bone and (what == 'STRATEGIC' and w.NukeWeapon or what == 'TACTICAL' and w.WeaponCategory == 'Missile'
                                and not w.NukeWeapon)
                            if mine then gun:SetTargetGround(at(x - 1, z - 1)) end -- without a target none begins
                            local rocket = mine and gun:CreateProjectile(bone)
                            if rocket and not rocket:BeenDestroyed() then
                                rocket.DamageData = rocket.DamageData or { DamageAmount = 0, DamageRadius = 0, DamageType = 'Normal' }
                                rocket:SetNewTargetGround(at(x - 1, z - 1))
                                table.insert(rockets, rocket)
                            end
                        end
                    end
                    for _, arm in some do if not shot(arm) then return false end end
                    return true
                end)
                for _, rocket in rockets do if not rocket:BeenDestroyed() then rocket:Destroy() end end
                foe:Destroy()
            end
        end
    end
    if not mine[1] or not alive(u) then return end
    all_layers()
    if alive(u) then defences() end
    for _, arm in mine do
        if arm.label == 'AutoOverCharge' and alive(u) then -- FAF's
            safely('SetAutoOvercharge', u, true)
            all_layers()
        end
    end
    if by then return end
    if alive(u) and u:TestToggleCaps('RULEUTC_WeaponToggle') then -- another gun
        safely('SetScriptBit', u, 'RULEUTC_WeaponToggle', not u:GetScriptBit('RULEUTC_WeaponToggle'))
        WaitTicks(10)
        if alive(u) then all_layers() end
    end
    if alive(u) and u:TestCommandCaps('RULEUCC_Dive') then
        local layer = u:GetCurrentLayer()
        IssueDive({ u })
        within(300, function() return not alive(u) or u:GetCurrentLayer() ~= layer end)
        WaitTicks(10)
        if alive(u) then all_layers() end
    end
    if alive(u) then defences(true) end -- in the end the others may be silenced
end

local function enhance(u, id, bp, targets, x, z)
    local all, names = bp.Enhancements, {}
    for name, e in all do
        if type(e) == 'table' and e.Slot and not string.find(name, 'Remove$') then table.insert(names, name) end
    end
    table.sort(names)
    local function order(name, on, off)
        u:SetBuildRate(math.max(10, (all[name].BuildTime or 0) / 4)) -- in forty ticks, or the stores do not keep up
        IssueScript({ u }, { TaskName = 'EnhanceTask', Enhancement = name })
        within(400, function() return not alive(u) or (on and u:HasEnhancement(on)) or (off and not u:HasEnhancement(off)) end)
        WaitTicks(3)
    end
    -- The last of what is in a slot: nothing else in it needs it.
    local function top(slot)
        for _, name in names do
            if all[name].Slot == slot and u:HasEnhancement(name) then
                local last = true
                for _, other in names do
                    if all[other].Prerequisite == name and u:HasEnhancement(other) then last = false end
                end
                if last then return name end
            end
        end
    end
    local function put(name)
        if not alive(u) or u:HasEnhancement(name) then return end
        local e = all[name]
        for _ = 1, 4 do
            local there = alive(u) and top(e.Slot)
            if not there or there == e.Prerequisite or not all[there .. 'Remove'] then break end
            order(there .. 'Remove', nil, there)
        end
        if e.Prerequisite then put(e.Prerequisite) end
        if alive(u) then order(name, name) end
    end
    for _, name in names do
        ask('enhanced', id .. ':' .. name)
        put(name)
        if alive(u) and u:HasEnhancement(name) then
            done('enhanced', id .. ':' .. name)
            shoot(u, id, bp, targets, x, z, name)
        end
    end
end

local function upgrade(u, id, to)
    ask('upgraded', id)
    local new
    local shipped = u.OnStartBuild
    u.OnStartBuild = function(self, product, order)
        new = product
        return shipped(self, product, order)
    end
    u:SetBuildRate(math.max(10, (__blueprints[to].Economy.BuildTime or 0) / 4))
    RemoveBuildRestriction(1, categories.ALLUNITS) -- FAF's, without the right headquarters
    IssueUpgrade({ u }, to)
    within(600, function() return new and not new:BeenDestroyed() and new:GetFractionComplete() == 1 and u:BeenDestroyed() end)
    if alive(new) and new:GetFractionComplete() == 1 then
        done('upgraded', id)
        WaitTicks(60) -- its radar is not on yet
        return new
    end
    return u
end

-- All that one unit goes through. `x`, `z` is the middle of its cell.
local function life(u, id, bp, targets, x, z)
    u:SetCanTakeDamage(false)
    WaitTicks(60) -- until it has opened: to switch it before is the scripts' own trouble
    if not alive(u) then return end
    for _, cap in SWITCHES do
        if u:TestToggleCaps(cap) then
            ask('switched', id .. ':' .. cap)
            local was = u:GetScriptBit(cap)
            safely('SetScriptBit', u, cap, not was)
            WaitTicks(4)
            local on = alive(u) and u:GetScriptBit(cap) == not was
            if alive(u) then safely('SetScriptBit', u, cap, was) end
            WaitTicks(4)
            if not alive(u) or on and u:GetScriptBit(cap) == was then done('switched', id .. ':' .. cap) end
            if not alive(u) then return end -- a fire beetle's switch blows it up
        end
    end
    if moves(bp) then
        ask('moved', id)
        local from = { unpack(u:GetPosition()) }
        local to = at(x - 9, z - 9)
        if bp.Physics.MotionType == 'RULEUMT_Air' then
            -- It takes what is near for reached, and may have hunted its way there by itself.
            to = at(from[1] + (from[1] < 512 and 45 or -45), from[3])
        end
        local way = VDist2(from[1], from[3], to[1], to[3])
        IssueClearCommands({ u }) -- it may have gone for an enemy by itself, and would again
        IssueMove({ u }, to)
        within(900, function()
            local p = alive(u) and u:GetPosition()
            if p and VDist2(p[1], p[3], to[1], to[3]) < way - 3 then done('moved', id) end
            return not p or did.moved[id]
        end)
        if alive(u) and not did.moved[id] then
            local p = u:GetPosition()
            LOG(string.format('every_unit: %s has moved %.1f %.1f, %d orders, layer %s, mobile %s', id, p[1] - from[1], p[3] - from[3],
                table.getn(u:GetCommandQueue()), u:GetCurrentLayer(), tostring(u:IsMobile())))
        end
        if alive(u) then IssueClearCommands({ u }) end
    end
    if alive(u) then shoot(u, id, bp, targets, x, z) end
    if alive(u) and (bp.Enhancements or (bp.General.UpgradesTo or '') ~= '') then
        if bp.Enhancements then enhance(u, id, bp, targets, x, z) end
        local to = bp.General.UpgradesTo or ''
        if alive(u) and to ~= '' and __blueprints[to] then u = upgrade(u, id, to) end
    end
    ask('died', id)
    if alive(u) then safely('Kill', u) end
    if within(900, function() return u:BeenDestroyed() end) then done('died', id) end
end

-- Runs one function for each id of a batch, each in its cell, and waits for all.
local function side_by_side(f, ids, one)
    clear(f)
    WaitTicks(3)
    local left = 0
    for i, id in ids do
        local n, name = i, id
        left = left + 1
        ForkThread(function() -- one that dies is in the log, and the batch goes on without it
            one(name, __blueprints[name], cell(f, n))
            left = left - 1
        end)
    end
    within(20000, function()
        if math.mod(GetGameTick(), 3) == 0 then pay() end
        return left == 0
    end)
    WaitTicks(40) -- what still runs of them has its say
end

local function made(id, bp, x, z)
    ask('made', id)
    deposit(bp, x, z)
    local u = place(string.upper(id), x, z) -- however it is written, its name is the blueprint's
    -- FAF's HARMS puts another unit in its place when it is finished.
    if alive(u) and u:GetUnitId() == id or not alive(u) and table.getn(GetUnitsInRect(Rect(x - 1, z - 1, x + 1, z + 1)) or {}) > 0 then done('made', id) end
    if not alive(u) then return end
    local targets = {}
    local function target(kind, dx, dz, layer)
        local t = place(kind, x + dx, z + dz, 'ARMY_2')
        t:SetCanTakeDamage(false)
        t:SetCanBeKilled(false)
        t:SetFireState(1)
        table.insert(targets, { unit = t, layer = layer })
        return t
    end
    if guns(bp)[1] then
        if wet(bp) then
            target('ues0103', 16, 4, 'Water')
            target('ues0203', 14, 14, 'Sub')
        else target('uel0201', 16, 4, 'Land') end
        local plane = target('uea0107', 12, -10, 'Air')
        IssuePatrol({ plane }, at(x + 12, z - 14))
        IssuePatrol({ plane }, at(x + 12, z + 14))
    end
    life(u, id, bp, targets, x, z)
    for _, t in targets do if not t.unit:BeenDestroyed() then t.unit:Destroy() end end
end

-- A walker shoots its torpedoes under water, and the Czar its depth charges over it.
local function over_water(id, bp, x, z)
    local u = CreateUnitHPR(id, 'ARMY_1', x, bp.Physics.MotionType == 'RULEUMT_Air' and GetSurfaceHeight(x, z) or level(x, z), z, 0, 0, 0)
    u:SetCanTakeDamage(false)
    local targets = {}
    for kind, layer in { ues0103 = 'Water', ues0203 = 'Sub' } do
        local t = place(kind, x + 14, layer == 'Sub' and z + 14 or z + 2, 'ARMY_2')
        t:SetCanTakeDamage(false)
        t:SetCanBeKilled(false)
        t:SetFireState(1)
        table.insert(targets, { unit = t, layer = layer })
    end
    WaitTicks(60)
    if alive(u) then shoot(u, id, bp, targets, x, z) end
    if not u:BeenDestroyed() then u:Destroy() end
    for _, t in targets do if not t.unit:BeenDestroyed() then t.unit:Destroy() end end
end

-- The way a player gets it: from a factory or an engineer. What only another
-- building turns into is upgraded to, above.
local BUILDERS
local unasked = {} -- who is not built here, for the log
local helpers = {} -- those who build: next door one of them would pass for the product
local function builder_of(id)
    local best, rank
    for _, b in BUILDERS[id] or {} do
        local bp = __blueprints[b]
        local building = has(bp, 'STRUCTURE')
        local r
        if has(__blueprints[id], 'STRUCTURE') then r = not building and (has(bp, 'COMMAND') and 2 or 1)
        else r = building and 1 or (has(bp, 'ENGINEER') and 2 or 3) end
        if r and (not rank or r < rank or (r == rank and b < best)) then best, rank = b, r end
    end
    return best
end
local function built(id, bp, x, z)
    local by = builder_of(id)
    if not by or __blueprints[by].General.UpgradesTo == id then
        local why = by and 'is only upgraded to' or 'has none but what turns into it, or none at all'
        unasked[why] = (unasked[why] or '') .. ' ' .. id
        return
    end
    ask('built', id)
    deposit(bp, x, z)
    local factory = has(__blueprints[by], 'STRUCTURE')
    local b = place(by, factory and x or x - 15, z)
    helpers[b:GetEntityId()] = true
    b:SetCanTakeDamage(false)
    WaitTicks(5)
    if __blueprints[by].Enhancements then -- it may need one for that
        for name, e in __blueprints[by].Enhancements do
            if type(e) == 'table' and e.BuildableCategoryAdds then b:CreateEnhancement(name) end
        end
    end
    b:SetBuildRate(math.max(50, (bp.Economy.BuildTime or 0) / 4)) -- in forty ticks
    RemoveBuildRestriction(1, categories.ALLUNITS)
    if factory then IssueBuildFactory({ b }, id, 1)
    else IssueBuildMobile({ b }, at(x, z), id, {}) end
    local new
    within(600, function()
        for _, u in brain:GetListOfUnits(categories.ALLUNITS, false) or {} do
            local p = u:GetPosition()
            local far = VDist2(p[1], p[3], x, z)
            -- FAF's HARMS puts another unit in its place when it is finished.
            if not helpers[u:GetEntityId()] and u:GetFractionComplete() == 1
                and (u:GetUnitId() == id and far < 38 or has(bp, 'STRUCTURE') and far < 0.6) then new = u end
        end
        return new
    end)
    if not new then
        local p = b:GetPosition()
        LOG(string.format('every_unit: %s not built by %s, %d orders, %.1f %.1f from the middle, building %s, may %s', id, by,
            table.getn(b:GetCommandQueue()), p[1] - x, p[3] - z, tostring(b.UnitBeingBuilt and not b.UnitBeingBuilt:BeenDestroyed()
            and b.UnitBeingBuilt:GetFractionComplete()), tostring(b:CanBuild(id))))
        return
    end
    done('built', id)
    WaitTicks(60) -- it leaves the factory, or opens
    if alive(new) then safely('Kill', new) end
    within(900, function() return new:BeenDestroyed() end)
end

-- The first error of each type, and those that no type could be found for.
local first, errors, strays = {}, 0, {}
-- The scripts' own faults, read through; they are counted apart. The register of the
-- shipped faults (tests/data) is for threads that die, and these are none.
local OWN, own = {
    -- FAF's Aeon support commander: to take the Reacton Refractor off, it looks among the
    -- enhancements of its blueprint for one with the name of the gun. There is none.
    { '/ual0301_script.lua', "arithmetic on field `NewDamageMod'" },
}, 0
local function is_own(text)
    for _, fault in OWN do
        if string.find(string.lower(text), fault[1], 1, true) and string.find(text, fault[2], 1, true) then return true end
    end
    return false
end
local function plain(text) return string.gsub(text, '%d+', 'N') end
local budget = 80
local function look_at(f, ids, one)
    local said = {}
    for _, text in gate.errors() do
        if is_own(text) then own = own + 1 else table.insert(said, text) end
    end
    errors = errors + table.getn(said)
    local open = {}
    for _, text in said do
        local whose
        for _, id in ids do
            if string.find(string.lower(text), id, 1, true) then whose = id break end
        end
        if whose then first[whose] = first[whose] or text
        else open[plain(text)] = text end
    end
    if not next(open) then return end
    for _, id in ids do
        if not next(open) or budget == 0 then break end
        if not first[id] then
            budget = budget - 1
            side_by_side(f, { id }, one)
            for _, text in gate.errors() do
                if not is_own(text) then first[id] = first[id] or text end
                open[plain(text)] = nil
            end
        end
    end
    for _, text in open do table.insert(strays, text .. ' (one of ' .. table.concat(ids, ' ') .. ')') end
end

ForkThread(function()
    WaitTicks(1)
    brain = GetArmyBrain('ARMY_1')
    SetIgnoreArmyUnitCap(1, true)
    SetIgnoreArmyUnitCap(2, true)
    SetAlliance('ARMY_1', 'ARMY_2', 'Enemy')
    brain:GiveStorage('MASS', 1e7)
    brain:GiveStorage('ENERGY', 1e8)
    pay()
    local ids, by = buildable()
    BUILDERS = by
    -- A deposit is there for good, and nothing else is built on it: a field for those.
    local dry, sea, ore, sides = {}, {}, {}, {}
    for _, id in ids do
        local bp = __blueprints[id]
        local digs = has(bp, 'MASSEXTRACTION') or has(bp, 'HYDROCARBON')
        table.insert(wet(bp) and sea or digs and ore or dry, id)
        sides[string.sub(id, 2, 2)] = true
    end
    local n = 0
    for _ in sides do n = n + 1 end
    gate.row(n >= 4 and sea[1] and dry[1], table.getn(ids) .. ' units a player can build, ' .. table.getn(sea) .. ' of them for the water')
    gate.errors() -- of the start of the game
    for _, id in ids do arms(id, __blueprints[id]) end -- all of them have a reason until they are asked
    for _, part in { { field(false), dry }, { field(false), ore }, { field(true), sea } } do
        local f, all = part[1], part[2]
        clear(f)
        for start = 1, table.getn(all), BATCH do
            local batch = {}
            for i = start, math.min(start + BATCH - 1, table.getn(all)) do table.insert(batch, all[i]) end
            for _, one in { made, built } do
                side_by_side(f, batch, one)
                look_at(f, batch, one)
            end
        end
        clear(f)
    end
    local again = {}
    for _, id in dry do
        local bp = __blueprints[id]
        local more = false
        for _, arm in arms(id, bp) do
            for from, to in arm.w.FireTargetLayerCapsTable or {} do
                if not arm.why and not arm.by and not asked.shot[arm.key] and moves(bp) and type(to) == 'string'
                    and (from == 'Seabed' or from == 'Sub' or bp.Physics.MotionType == 'RULEUMT_Air')
                    and (string.find(to, 'Water') or string.find(to, 'Sub')) then more = true end
            end
        end
        if more then table.insert(again, id) end
    end
    if again[1] then
        local f = fields[3]
        for start = 1, table.getn(again), BATCH do
            local batch = {}
            for i = start, math.min(start + BATCH - 1, table.getn(again)) do table.insert(batch, again[i]) end
            side_by_side(f, batch, over_water)
            look_at(f, batch, over_water)
        end
        clear(f)
    end
    result('made', 'are made')
    result('switched', 'switches go on and off')
    result('moved', 'move')
    result('shot', 'guns shoot')
    local all, some, needy, silent, never = {}, {}, {}, {}, {}
    for gun in asked.shot do
        all[kinds[gun]] = (all[kinds[gun]] or 0) + 1
        if did.shot[gun] then some[kinds[gun]] = (some[kinds[gun]] or 0) + 1 end
        if did.shot[gun] == 'helped' then table.insert(needy, gun) end
        if did.shot[gun] == 'silent' then table.insert(silent, gun) end
    end
    for kind, n in all do LOG('every_unit: guns, ' .. kind .. ': ' .. (some[kind] or 0) .. ' of ' .. n) end
    table.sort(needy)
    LOG('every_unit: ' .. table.getn(needy) .. ' of them had to be given the target: ' .. table.concat(needy, ' '))
    table.sort(silent)
    LOG('every_unit: ' .. table.getn(silent) .. ' only with the other guns silent: ' .. table.concat(silent, ' '))
    for gun, why in reason do
        if not asked.shot[gun] then
            never[why] = never[why] or {}
            table.insert(never[why], gun)
        end
    end
    for why, list in never do
        table.sort(list)
        LOG('every_unit: never asked, ' .. table.getn(list) .. ', it ' .. why .. ': ' .. table.concat(list, ' '))
    end
    result('enhanced', 'enhancements are put on')
    result('upgraded', 'are upgraded')
    result('died', 'die and are gone')
    result('built', 'are built by their factory or engineer')
    for why, list in unasked do LOG('every_unit: not asked for a builder, it ' .. why .. ':' .. list) end
    local types = {}
    for id in first do table.insert(types, id) end
    table.sort(types)
    for i, id in types do types[i] = '\n    ' .. id .. ': ' .. first[id] end
    for _, text in strays do table.insert(types, '\n    ' .. text) end
    gate.row(errors == 0, errors .. ' errors in the scripts, of ' .. table.getn(types) .. ' kinds or units, and ' .. own .. ' that are their own' .. table.concat(types))
    gate.done()
end)
