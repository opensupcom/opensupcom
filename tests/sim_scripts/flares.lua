-- An entity that a script makes belongs to its owner's army (exe 0x00698e38 to 0x00698f52).
-- FAF's flares ask themselves for their army and turn away what is an enemy of it; vanilla's
-- ask whether the other is of another army.
-- Every weapon of the mounted game whose shot carries a flare or a depth charge: a missile, or
-- a torpedo, of an enemy, of an ally and of its own army flies past such a shot. And the Aeon
-- tower beside a building that is shot at.
gate.want = 6
gate.ticks = 8000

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

ForkThread(function()
    WaitTicks(1)
    SetAlliance(1, 2, 'Enemy')
    SetAlliance(1, 3, 'Ally')
    SetAlliance(2, 3, 'Enemy')
    local x, z = site(100)
    local ground = GetSurfaceHeight(x + 50, z + 50)
    local high = ground + 60

    -- What the scripts hang on a shot, as they make it.
    local made
    local module = import('/lua/defaultantiprojectile.lua')
    for _, class in { module.Flare, module.DepthCharge } do
        local shipped = class.OnCreate
        class.OnCreate = function(self, spec)
            shipped(self, spec)
            if made then table.insert(made, self) end
        end
    end
    local sender = {}
    for army = 1, 3 do
        sender[army] = CreateUnitHPR('uel0001', 'ARMY_' .. army, x + 10 * army, ground, z + 95, 0, 0, 0)
        sender[army]:SetFireState(1)
        sender[army]:SetCanTakeDamage(false)
    end
    local faf = sender[1].Blueprint ~= nil

    -- A shot of the weapon and what hangs on it. Vanilla's muzzle function does not hand the
    -- shot back. A weapon that needs a target for this has nothing to do with flares.
    local function fire(weapon, w)
        local shot
        local shipped = moho.weapon_methods.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            shot = shipped(self, bone)
            return shot
        end
        made = {}
        weapon:SetTargetGround(Vector(x + 50, ground, z + 90))
        pcall(weapon.CreateProjectileAtMuzzle, weapon, w.RackBones[1].MuzzleBones[1])
        local hung = made
        made = nil
        return shot, hung
    end
    -- The game's own, straight on and at its own speed only.
    local function pass_by(army, torpedo, ax, ay, az)
        local from = sender[army]:GetPosition()
        local on = Vector(ax + 500, ay, az)
        local it = gate.send(sender[army], torpedo and '/projectiles/tananglertorpedo01/tananglertorpedo01_proj.bp'
            or '/projectiles/tifmissilecruise01/tifmissilecruise01_proj.bp', on, ax - from[1], ay - from[2], az - from[3], 1, 0, 0)
        it.Trash:Destroy()
        it:SetNewTargetGround(on)
        it:TrackTarget(true) -- or it says of nothing that it is its target
        it:SetTurnRate(0)
        it:SetAcceleration(0)
        it:SetBallisticAcceleration(0)
        it:SetMaxSpeed(10)
        it:SetVelocity(10, 0, 0)
        it:SetLifetime(100)
        it:SetDestroyOnWater(false)
        return it
    end

    local strange, all, held, judged, wrong = 0, 0, {}, 0, {}
    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and bp.Weapon and bp.Categories and not string.find(id, '[/_]') then
            for _, w in bp.Weapon do
                local only = w.TargetRestrictOnlyAllow or ''
                if w.ProjectileId and (string.find(only, 'MISSILE') or string.find(only, 'TORPEDO')) then
                    table.insert(ids, id)
                    break
                end
            end
        end
    end
    table.sort(ids)
    for _, id in ids do
        local unit = CreateUnitHPR(id, 'ARMY_1', x + 50, ground, z + 50, 0, 0, 0)
        for i = 1, unit:GetWeaponCount() do
            local weapon = unit:GetWeapon(i)
            local w = weapon:GetBlueprint()
            local only = w.TargetRestrictOnlyAllow or ''
            local torpedo = string.find(only, 'TORPEDO')
            if w.ProjectileId and (torpedo or string.find(only, 'MISSILE')) and not held[w.ProjectileId .. only] then
                -- One that has turned something away is hit by it, so each gets a shot of its own.
                local taken, works = {}
                for army = 1, 3 do
                    local shot, hung = fire(weapon, w)
                    if shot and hung[1] then
                        works = true
                        for _, one in hung do
                            all = all + 1
                            if one:GetArmy() ~= unit:GetArmy() then strange = strange + 1 end
                        end
                        shot:SetLifetime(100)
                        shot:TrackTarget(false)
                        shot:SetAcceleration(0)
                        shot:SetBallisticAcceleration(0)
                        shot:SetVelocity(0, 0, 0)
                        shot:SetDestroyOnWater(false)
                        shot:SetPosition(Vector(x + 50, high, z + 50), true)
                        WaitTicks(2)
                        local missile = pass_by(army, torpedo, x + 20, high, z + 52)
                        for tick = 1, 60 do
                            WaitTicks(1)
                            if missile:BeenDestroyed() or missile:GetTrackingTarget() == shot then taken[army] = true break end
                        end
                        if not missile:BeenDestroyed() then missile:Destroy() end
                    end
                    if shot and not shot:BeenDestroyed() then shot:Destroy() end
                end
                if works then
                    held[w.ProjectileId .. only] = true
                    judged = judged + 1
                    LOG(string.format('  %s %s: an enemy\'s %s is turned away %s, an ally\'s %s, its own %s', id, tostring(w.Label), torpedo and 'torpedo' or 'missile',
                        tostring(taken[2] or false), tostring(taken[3] or false), tostring(taken[1] or false)))
                    if not taken[2] then wrong.enemy = (wrong.enemy or 0) + 1 end
                    if taken[1] then wrong.own = (wrong.own or 0) + 1 end
                    -- Vanilla's script takes an ally's for a stranger's.
                    if (taken[3] or false) == faf then wrong.ally = (wrong.ally or 0) + 1 end
                end
            end
        end
        unit:Destroy()
        WaitTicks(1)
    end
    gate.row(all > 0 and strange == 0, all .. ' flares and depth charges on the shots of army 1: ' .. strange .. ' belong to another army or none')
    gate.row(judged >= 2 and not wrong.enemy, judged .. ' weapons work with them: ' .. (wrong.enemy or 0) .. ' let an enemy\'s missile or torpedo pass')
    gate.row(judged >= 2 and not wrong.own, (wrong.own or 0) .. ' turn away one of their own army')
    gate.row(judged >= 2 and not wrong.ally, (wrong.ally or 0) .. (faf and ' turn away an ally\'s' or ' do not take an ally\'s for a stranger\'s, as vanilla\'s script does'))

    -- Vanilla's Loyalist carries a field that sends back what is an enemy of its army. FAF's
    -- does it with a weapon.
    local fields = {}
    local shipped = module.MissileRedirect.OnCreate
    module.MissileRedirect.OnCreate = function(self, spec)
        shipped(self, spec)
        table.insert(fields, self)
    end
    local bot = CreateUnitHPR('url0303', 'ARMY_1', x + 50, ground, z + 50, 0, 0, 0)
    WaitTicks(5)
    local sent_back
    if fields[1] then
        local at = fields[1]:GetPosition()
        local missile = pass_by(2, false, at[1] - 20, at[2] + 2, at[3] + 2)
        for tick = 1, 40 do
            WaitTicks(1)
            if missile:BeenDestroyed() then break end
            if missile:GetTrackingTarget() == sender[2] then sent_back = true break end
        end
        if not missile:BeenDestroyed() then missile:Destroy() end
    end
    bot:Destroy()
    gate.row(sent_back or not fields[1], fields[1] and 'the field of a Loyalist sends an enemy\'s missile back to who shot it: ' .. tostring(sent_back or false)
        or 'no Loyalist of this game carries a field')

    -- The tower. The same missiles without it: all of them arrive.
    local arrived = {}
    for _, with in { false, true } do
        local target = CreateUnitHPR('ueb0101', 'ARMY_1', x + 80, ground, z + 50, 0, 0, 0)
        target:SetMaxHealth(10000000)
        target:SetHealth(target, 10000000)
        local tower = with and CreateUnitHPR('uab4201', 'ARMY_1', x + 72, ground, z + 50, 0, 0, 0)
        if tower then tower:SetCanTakeDamage(false) end
        local silo = CreateUnitHPR('ueb2108', 'ARMY_2', x, ground, z + 50, 0, 0, 0)
        WaitTicks(5)
        silo:GiveTacticalSiloAmmo(6)
        for _ = 1, 6 do IssueTactical({ silo }, target) end
        local hits = 0
        local hurt = target.OnDamage
        target.OnDamage = function(self, by, amount, vector, kind)
            hits = hits + 1
            return hurt(self, by, amount, vector, kind)
        end
        WaitTicks(900)
        arrived[with] = hits
        silo:Destroy()
        target:Destroy()
        if tower then tower:Destroy() end
        WaitTicks(5)
    end
    gate.row(arrived[false] >= 6 and arrived[true] * 2 < arrived[false], 'six missiles hurt the factory ' .. arrived[false] .. ' times, with an Aeon defence beside it ' .. arrived[true])
    gate.done()
end)
