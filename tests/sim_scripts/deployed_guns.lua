-- Heavy mobile artillery with an order to attack unpacks where it comes into range, fires, and
-- packs only to go on. While it unpacks its script switches the gun off, and a gun that is
-- switched off does not look at its target; the unit stays where it is until it does (exe
-- 0x005df99e).
gate.want = 15
gate.ticks = 9000

local function site(size)
    for z = 60, 964 - size, 10 do
        for x = 60, 964 - size, 10 do
            local good, first = true, GetTerrainHeight(x, z)
            for dz = 0, size, 5 do
                for dx = 0, size, 5 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = math.abs(ground - first) < 1.5 and ground == GetSurfaceHeight(x + dx, z + dz)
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
    local x, z = site(90)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 95, z + 95)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(id, army, dx, dz)
        return CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    -- Where its shells come down, how often it unpacks and how far it goes.
    local function watch(unit)
        local seen = { hits = {}, unpacks = 0, moved = 0, from = { unpack(unit:GetPosition()) } }
        local gun = unit:GetWeapon(1)
        gun:SetFiringRandomness(0)
        local make = gun.CreateProjectileAtMuzzle
        gun.CreateProjectileAtMuzzle = function(self, muzzle)
            seen.stood = seen.stood or { unpack(unit:GetPosition()) }
            local shell = make(self, muzzle)
            if shell and not shell:BeenDestroyed() then
                local impact = shell.OnImpact
                shell.OnImpact = function(self, with, other)
                    table.insert(seen.hits, { unpack(self:GetPosition()) })
                    return impact(self, with, other)
                end
            end
            return shell
        end
        ForkThread(function()
            local before = unit:IsMobile()
            while not unit:IsDead() do
                local now, at = unit:IsMobile(), unit:GetPosition()
                if before and not now then seen.unpacks = seen.unpacks + 1 end
                before = now
                seen.moved = math.max(seen.moved, VDist2(at[1], at[3], seen.from[1], seen.from[3]))
                WaitTicks(1)
            end
        end)
        return seen
    end

    local shots = {}
    for i, id in { 'uel0304', 'url0304' } do
        for j, far in { 26, 40, 60, 85 } do
            local dx = 40 * (i - 1) + 10 * j
            local gun = place(id, 'ARMY_1', dx, 89)
            local shot = { id = id, far = far, unit = gun, seen = watch(gun), at = { x + dx, 0, z + 89 - far } }
            shot.at[2] = GetSurfaceHeight(shot.at[1], shot.at[3])
            table.insert(shots, shot)
            IssueAttack({ gun }, shot.at)
        end
    end
    within(600, function()
        for _, shot in shots do
            if table.getn(shot.seen.hits) < 2 then return false end
        end
        return true
    end)
    for _, shot in shots do
        local off = 0
        for _, hit in shot.seen.hits do
            off = math.max(off, VDist2(hit[1], hit[3], shot.at[1], shot.at[3]))
        end
        local n = table.getn(shot.seen.hits)
        gate.row(n >= 2 and off < 2 and shot.seen.unpacks == 1 and shot.seen.moved < 0.1,
            shot.id .. ' at a place ' .. shot.far .. ' away: ' .. n .. ' shells, ' .. off .. ' off at the most, unpacked '
            .. shot.seen.unpacks .. ' times, moved ' .. shot.seen.moved)
        shot.unit:Destroy()
    end
    WaitTicks(5)

    -- The same with a unit as the target, out of reach at first.
    local foe = place('ueb1101', 'ARMY_2', 20, 0)
    foe:SetCanTakeDamage(false)
    local gun = place('uel0304', 'ARMY_1', 20, 89)
    gun:GetWeapon(1):ChangeMaxRadius(60)
    local seen = watch(gun)
    IssueAttack({ gun }, foe)
    local tick = within(900, function() return table.getn(seen.hits) >= 2 end)
    gate.row(tick and seen.unpacks == 1, 'at a building it has to go to: two shells after ' .. tostring(tick)
        .. ' ticks, unpacked ' .. seen.unpacks .. ' times')
    gate.row(seen.moved > 20 and seen.moved < 34, 'and it went no farther than it must: ' .. seen.moved)
    -- Sent to another one out of reach it packs, goes and fires again.
    local other = place('ueb1101', 'ARMY_2', 80, 0)
    other:SetCanTakeDamage(false)
    local fired = table.getn(seen.hits)
    IssueClearCommands({ gun })
    IssueAttack({ gun }, other)
    tick = within(1200, function()
        local last = seen.hits[table.getn(seen.hits)]
        return table.getn(seen.hits) > fired and VDist2(last[1], last[3], x + 80, z) < 5
    end)
    gate.row(tick, 'then at one farther on, after ' .. tostring(tick) .. ' ticks')
    gun:Destroy()

    foe:Destroy() -- or a launcher that drives past shoots at them
    other:Destroy()

    -- It stops where it comes into range, and stands there while it unpacks: the
    -- braking is no way to go. A launcher drove on until its doors were open.
    for _, case in { { 'uel0304', 5, 45 }, { 'uel0111', 35, 40 } } do
        local id, dx, reach = unpack(case)
        local unit = place(id, 'ARMY_1', dx, 5)
        unit:GetWeapon(1):ChangeMaxRadius(reach)
        local drive = watch(unit)
        IssueAttack({ unit }, { x + dx, GetSurfaceHeight(x + dx, z + 75), z + 75 })
        within(900, function() return drive.stood end)
        local short = drive.stood and VDist2(drive.stood[1], drive.stood[3], x + dx, z + 75) or 0
        gate.row(short > reach - 3 and short < reach + 0.5,
            id .. ' with a reach of ' .. reach .. ' fires from ' .. short .. ' away')
        unit:Destroy()
    end

    -- A target that drives off while the gun unpacks: it packs, follows and fires.
    local car = place('uel0101', 'ARMY_2', 65, 40)
    car:SetCanTakeDamage(false)
    car:SetFireState(1)
    gun = place('uel0304', 'ARMY_1', 65, 89)
    gun:GetWeapon(1):ChangeMaxRadius(40)
    seen = watch(gun)
    IssueAttack({ gun }, car)
    within(600, function() return not gun:IsMobile() end)
    IssueMove({ car }, { x + 65, GetSurfaceHeight(x + 65, z + 3), z + 3 })
    tick = within(1500, function()
        local last = seen.hits[table.getn(seen.hits)]
        return last and VDist2(last[1], last[3], x + 65, z + 3) < 5
    end)
    gate.row(tick and seen.unpacks == 2, 'at a car that drives off: a shell on it after ' .. tostring(tick)
        .. ' ticks, unpacked ' .. seen.unpacks .. ' times')
    gun:Destroy()
    car:Destroy()

    -- One that unpacks without having to stand still does not creep nearer meanwhile.
    local launcher = place('uel0111', 'ARMY_1', 60, 10)
    local crept = watch(launcher)
    IssueAttack({ launcher }, { x + 60, GetSurfaceHeight(x + 60, z + 40), z + 40 })
    WaitTicks(200)
    gate.row(crept.moved < 0.1, 'a missile launcher stands while it opens: moved ' .. crept.moved)
    gate.done()
end)
