-- What homes turns its nose, by TurnRate at most, and its speed is what is left of it along the
-- new way: a turn costs speed (exe 0x006a3c34, FAF 0x0069d1a4), and only the acceleration,
-- added afterwards along the nose, gives it back (0x006a2a12). And a shot lies at birth as the
-- muzzle it comes from, one made at a bone as the bone, a child as its parent, whichever way it
-- is carried (Moho 0x102b23f2, exe 0x006aa739).
local SHOOTERS = { { 'ues0203', 'Torpedo', 0 }, { 'uea0204', 'Torpedo', 18 }, { 'ueb2304', 'Missile', 0 } }
local ASIDE = { 2, 4, 10 }
gate.want = 2 * table.getn(SHOOTERS) + 2
gate.ticks = 4000

local function nose(e)
    local q = e:GetOrientation()
    local x, y, z, w = q[1], q[2], q[3], q[4]
    return { 2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y) }
end
local function dot(a, b) return a[1] * b[1] + a[2] * b[2] + a[3] * b[3] end

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    local x, z
    for tz = 60, 800, 20 do
        for tx = 60, 760, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 40, tz - 40, tx + 240, tz + 160)) or {}) == 0 then x, z = tx, tz end
        end
    end
    FlattenMapRect(x, z, 200, 120, sea - 15)
    FlattenMapRect(x + 150, z, 50, 120, sea + 2)
    WaitTicks(5)
    local children, worst_child = 0, 1
    for _, case in SHOOTERS do
        local id, name, up = unpack(case)
        local at = id == 'ueb2304' and x + 175 or x + 60
        local u = CreateUnitHPR(id, 'ARMY_1', at, math.max(sea, GetTerrainHeight(at, z + 20)) + up, z + 20, 0, 0, 0)
        u:SetCanTakeDamage(false)
        local gun
        for i = 1, u:GetWeaponCount() do
            if string.find(u:GetWeapon(i):GetBlueprint().Label, name) then gun = u:GetWeapon(i) end
        end
        for i = 1, u:GetWeaponCount() do u:GetWeapon(i):SetEnabled(false) end
        for _ = 1, 10 do
            IssueMove({ u }, Vector(at, sea, z + 100))
            IssueMove({ u }, Vector(at, sea, z + 20))
        end
        local muzzle = gun:GetBlueprint().RackBones[1].MuzzleBones[1]
        local worst, turned, along, said = 0, 0, 1, ''
        for _, aside in ASIDE do
            WaitTicks(40)
            local shot
            local way = { u:GetBoneDirection(muzzle) }
            gun:SetTargetGround(Vector(at, sea, z + 80)) -- without a target none begins
            shot = gun:CreateProjectileAtMuzzle(muzzle) or gun:CreateProjectile(muzzle)
            along = math.min(along, dot(nose(shot), way))
            -- Something to steer for, square to its way.
            -- A bomber's torpedo gets its goal in the water: it aims at nothing above it, and
            -- FAF's fall first and begin to home there.
            local bp = shot:GetBlueprint().Physics
            local track, goal, begun = shot.TrackTarget, nil, 0
            local function seek()
                local from, on = shot:GetPosition(), nose(shot)
                local flat = math.sqrt(on[1] * on[1] + on[3] * on[3])
                goal = Vector(from[1] + aside, from[2], from[3])
                if flat > 0.1 then goal = Vector(from[1] + aside * on[3] / flat, from[2], from[3] - aside * on[1] / flat) end
                shot:SetNewTargetGround(goal)
            end
            shot.TrackTarget = function(self, on)
                if on and not goal and self:GetPosition()[2] < sea then seek() end
                return track(self, on)
            end
            shot:SetCollideEntity(false)
            shot:ChangeMaxZigZag(0)
            if up == 0 then seek()
            elseif bp.TrackTarget then
                local p = shot:GetPosition()
                shot:SetNewTargetGround(Vector(p[1], sea - 2, p[3]))
            end
            local push, most, drawn = bp.Acceleration or 0, bp.MaxSpeed or 0, bp.AccelerationRange or 0
            local change, limit, set = shot.SetAcceleration, shot.SetMaxSpeed, shot.SetVelocity
            local touched
            shot.SetAcceleration = function(self, a) push, drawn = a, 0 return change(self, a) end
            shot.SetMaxSpeed = function(self, a) most = a return limit(self, a) end
            shot.SetVelocity = function(self, a, b, c) touched = true if b then return set(self, a, b, c) end return set(self, a) end
            local there, nearest = nil, 1000
            local before, was = { shot:GetVelocity() }, nose(shot)
            for t = 1, 100 do
                touched = false
                local pushed, top = push, most
                WaitTicks(1)
                if shot:BeenDestroyed() then break end
                if not goal and shot:GetPosition()[2] < sea - 0.5 then seek() end
                local now, is = { shot:GetVelocity() }, nose(shot)
                local speed = dot(now, is) * 10
                if goal and dot(was, is) < 0.99 and not touched and pushed == push and top == most then
                    turned = turned + 1
                    -- Its own draw from AccelerationRange, the same all the way.
                    if drawn > 0 then
                        local own = (speed - dot(before, is) * 10) * 10
                        if math.abs(own - push) <= drawn then push, pushed = own, own end
                        drawn = 0
                    end
                    local kept = dot(before, is) * 10 + pushed * 0.1
                    if top > 0 then kept = math.max(-top, math.min(kept, top)) end
                    worst = math.max(worst, math.abs(speed - kept))
                end
                before, was = now, is
                if goal then
                    local away = VDist3(shot:GetPosition(), goal)
                    begun = begun + 1
                    nearest = math.min(nearest, away)
                    if away < 1 and not there then there = begun end
                end
                if t == 3 then
                    local child = shot:CreateChildProjectile(shot:GetBlueprint().BlueprintId)
                    children = children + 1
                    worst_child = math.min(worst_child, dot(nose(child), was))
                    child:Destroy()
                end
            end
            said = said .. ' ' .. aside .. ' aside: ' .. (there and there .. ' ticks' or 'never, ' .. nearest .. ' at the nearest') .. ';'
            if not shot:BeenDestroyed() then shot:Destroy() end
        end
        gate.row(turned > 5 and worst < 0.05, id .. "'s shot turned in " .. turned .. ' ticks, and its speed was ' .. worst
            .. ' off its part along the new way at worst;' .. said)
        gate.row(along > 0.98, 'it left its muzzle along it: ' .. along)
        u:Destroy()
        WaitTicks(5)
    end
    gate.row(children > 5 and worst_child > 0.999, children .. ' children lie as their parents: ' .. worst_child)
    local u = CreateUnitHPR('ues0201', 'ARMY_1', x + 60, sea, z + 60, 0, 1, 0)
    WaitTicks(5)
    local shot = u:CreateProjectileAtBone('/projectiles/TDFGauss01/TDFGauss01_proj.bp', 0)
    local way = { u:GetBoneDirection(0) }
    gate.row(dot(nose(shot), way) > 0.999, 'one made at a bone lies as the bone: ' .. dot(nose(shot), way))
    gate.done()
end)
