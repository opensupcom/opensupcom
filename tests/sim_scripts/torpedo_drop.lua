-- A torpedo that is made above the water comes down into it at its own speed. What stays under
-- water is held down once it is in it (exe 0x006a2f31 asks for both), and does not point out of
-- it there (0x006a3a27). One that homes from the start flies through the air to its ship:
-- homing asks for no water, and what homes has no gravity, whatever UseGravity says
-- (0x006a2a01). So do those of vanilla's UEF and Cybran bombers; the others and FAF's fall
-- first. A torpedo defence may shoot at what is in the water and at nothing above it
-- (0x005decc2).
local SHOOTERS = { { 'ues0201', 0 }, { 'uea0204', 18 }, { 'ura0204', 18 }, { 'uaa0204', 18 }, { 'xsa0204', 18 } }
gate.want = 4 * table.getn(SHOOTERS) + 2
gate.ticks = 8000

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
    WaitTicks(5)
    local defended = 0
    for _, case in SHOOTERS do
        local id, up = unpack(case)
        local target = CreateUnitHPR('ues0201', 'ARMY_2', x + 140, sea, z + 60, 0, 0, 0)
        target:SetFireState(1)
        target:SetMaxHealth(1000000)
        target:SetHealth(target, 1000000)
        local u = CreateUnitHPR(id, 'ARMY_1', x + (up > 0 and 40 or 100), sea + up, z + 60, 0, math.pi / 2, 0)
        u:SetCanTakeDamage(false)
        WaitTicks(5)
        local health = target:GetHealth()
        local n, jump, rose, highest, nose, enters = 0, 0, 0, 0, 0, nil
        -- The defence of a ship beside the target: what it aims at, and how high that is.
        local guard = CreateUnitHPR('uas0201', 'ARMY_2', x + 128, sea, z + 72, 0, 0, 0)
        guard:SetMaxHealth(1000000)
        guard:SetHealth(guard, 1000000)
        local defence, aimed, taken, above, wet, run, last_wet = nil, 0, 0, 0, 0, 0, 0
        for i = 1, guard:GetWeaponCount() do
            if string.find(guard:GetWeapon(i):GetBlueprint().TargetRestrictOnlyAllow or '', 'TORPEDO') then defence = guard:GetWeapon(i) end
        end
        local reach, too_near = defence:GetBlueprint().MaxRadius, defence:GetBlueprint().MinRadius or 0
        local function within_reach(at)
            local far = VDist2(at[1], at[3], x + 128, z + 72)
            return at[2] < sea and far < reach and far > too_near
        end
        local watching = true
        ForkThread(function()
            while watching do
                local shot = defence:GetCurrentTarget()
                if shot and not shot:BeenDestroyed() then
                    aimed = aimed + 1
                    if within_reach(shot:GetPosition()) then taken = taken + 1 end
                    above = math.max(above, shot:GetPosition()[2] - sea)
                end
                WaitTicks(1)
            end
        end)
        local function follow(shot)
            n = n + 1
            local split = shot.CreateChildProjectile
            shot.CreateChildProjectile = function(self, bp)
                local child = split(self, bp)
                follow(child)
                return child
            end
            -- The most it can turn in a tick.
            local rate = shot:GetBlueprint().Physics.TurnRate or 0
            local told = shot.SetTurnRate
            shot.SetTurnRate = function(self, to)
                rate = math.max(rate, to)
                return told(self, to)
            end
            ForkThread(function()
                local last = { unpack(shot:GetPosition()) }
                local bx, before, bz = shot:GetVelocity()
                highest = math.max(highest, last[2] - sea)
                while true do
                    WaitTicks(1)
                    if shot:BeenDestroyed() then return end
                    local at = { unpack(shot:GetPosition()) }
                    local vx, vy, vz = shot:GetVelocity()
                    -- Something for that defence to shoot at.
                    if within_reach(at) and EntityCategoryContains(categories.TORPEDO - categories.UNTARGETABLE, shot) and GetGameTick() > last_wet then
                        run = last_wet == GetGameTick() - 1 and run + 1 or 1
                        wet, last_wet = math.max(wet, run), GetGameTick()
                    end
                    if at[2] < sea - 0.02 and last[2] < sea - 0.02 then
                        -- As steep as it can be by now, and then no higher, one ogrid ahead,
                        -- than the surface: what is left of the way is its facing.
                        local steep = math.min(math.pi / 2, math.atan2(before, math.sqrt(bx * bx + bz * bz)) + rate * math.pi / 1800)
                        local up, on = math.sin(steep), math.cos(steep)
                        if up > sea - last[2] then up = (sea - last[2]) / math.sqrt(on * on + math.pow(sea - last[2], 2) + 1e-9) end
                        nose = math.max(nose, vy / math.sqrt(vx * vx + vy * vy + vz * vz + 1e-9) - up)
                    elseif at[2] < sea and not enters then
                        enters = VDist2(at[1], at[3], x + 140, z + 60)
                    end
                    -- How much further down it is than its own speed would take it.
                    jump = math.max(jump, last[2] - at[2] - math.max(math.abs(vy), math.abs(before)))
                    bx, before, bz = vx, vy, vz
                    if last[2] < sea - 0.2 then rose = math.max(rose, at[2] - sea) end
                    last = at
                end
            end)
        end
        for i = 1, u:GetWeaponCount() do
            local gun = u:GetWeapon(i)
            if gun:GetBlueprint().WeaponCategory == 'Anti Navy' then
                local make = gun.CreateProjectileAtMuzzle
                gun.CreateProjectileAtMuzzle = function(self, muzzle)
                    local shot = make(self, muzzle)
                    if shot and not shot:BeenDestroyed() then follow(shot) end
                    return shot
                end
            end
        end
        IssueAttack({ u }, target)
        local waited = 0
        while waited < 900 and (n == 0 or target:GetHealth() == health) do
            WaitTicks(1)
            waited = waited + 1
        end
        WaitTicks(30)
        gate.row(n > 0 and jump < 1 and rose <= 0, id .. ' lets ' .. n .. ' go, from ' .. highest
            .. ' over the water; the worst step down is ' .. jump .. ' more than their speed')
        watching = false
        gate.row(nose < 0.01, 'it goes into the water ' .. tostring(enters) .. ' from the ship and points out of it by ' .. nose)
        -- And it does aim, wherever one is under water within its reach for longer than
        -- it takes to look twice. One that it hits before that it has aimed at as well.
        local looks = 20 * (defence:GetBlueprint().TargetCheckInterval or 1)
        if taken > 0 then defended = defended + 1 end
        gate.row(above < 0.1 and (aimed > 0 or wet <= looks), 'the defence aimed at those of ' .. id .. ' for ' .. aimed .. ' ticks, ' .. taken
            .. ' of them within its reach, at what was ' .. above .. ' over the water at most; it had one there for ' .. wet .. ' at a stretch, and looks twice in ' .. looks)
        gate.row(target:GetHealth() < health, 'and they take ' .. health - target:GetHealth() .. ' off a ship')
        u:Destroy()
        target:Destroy()
        guard:Destroy()
        WaitTicks(5)
    end
    gate.row(defended >= 1, 'the defence aimed at a torpedo within its reach with ' .. defended .. ' of the shooters')
    -- FAF's submarine gives a torpedo its own way, and the weapon says how fast (exe
    -- 0x006dd342): one under way shoots at that speed and not at its own. One that
    -- stands has no way to give, and the torpedo starts from nothing.
    local sub = CreateUnitHPR('ues0203', 'ARMY_1', x + 60, sea, z + 20, 0, 0, 0)
    local ship = CreateUnitHPR('ues0201', 'ARMY_2', x + 85, sea, z + 60, 0, 0, 0)
    for _, u in { sub, ship } do
        u:SetCanTakeDamage(false)
        u:SetCanBeKilled(false)
    end
    ship:SetFireState(1)
    for _ = 1, 10 do
        IssueMove({ sub }, Vector(x + 60, sea, z + 100))
        IssueMove({ sub }, Vector(x + 60, sea, z + 20))
    end
    local n, under_way, least, most = 0, 0, 1000, 0
    local gun = sub:GetWeapon(1)
    local make = gun.CreateProjectileAtMuzzle
    gun.CreateProjectileAtMuzzle = function(self, muzzle)
        local shot = make(self, muzzle)
        local sx, _, sz = sub:GetVelocity()
        if shot and not shot:BeenDestroyed() then
            n = n + 1
            if math.sqrt(sx * sx + sz * sz) * 10 > 0.5 then
                local a, b, c = shot:GetVelocity()
                local speed = math.sqrt(a * a + b * b + c * c) * 10
                under_way, least, most = under_way + 1, math.min(least, speed), math.max(most, speed)
            end
        end
        return shot
    end
    WaitTicks(900)
    local stated = gun:GetBlueprint().MuzzleVelocity
    gate.row(under_way >= 4 and least > stated - 0.1 and most < stated + 0.1, 'a submarine under way sends ' .. under_way
        .. ' torpedoes at ' .. least .. ' to ' .. most .. '; its weapon says ' .. stated)
    gate.done()
end)
