-- A weapon has one target, and it may be a place. An attack order on the ground is carried out:
-- the unit closes in, shoots AttackGroundTries times when another order waits (exe 0x005dfba4),
-- for ever when none does, and goes on. The order goes to the back then, so several of them go
-- round (0x0059faab). SetTargetGround aims the turret for a scripted shot; one without any aim
-- leaves along the barrel.
gate.want = 23
gate.ticks = 6000

-- A square of level dry land.
local function site(size)
    for z = 60, 960 - size, 10 do
        for x = 60, 960 - size, 10 do
            local good, first = true, GetTerrainHeight(x, z)
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local h = GetTerrainHeight(x + dx, z + dz)
                    good = math.abs(h - first) < 1.5 and h > GetSurfaceHeight(x + dx, z + dz) - 0.01
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

local X, Z
local function at(dx, dz) return { X + dx, GetSurfaceHeight(X + dx, Z + dz), Z + dz } end
local function place(bp, dx, dz)
    local p = at(dx, dz)
    return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
end
local function flat(a, b) return VDist2(a[1], a[3], b[1], b[3]) end

-- Every shot of one weapon: when it left and where it came down.
local function log_shots(gun)
    local shots, tick = {}, 0
    ForkThread(function()
        while true do
            WaitTicks(1)
            tick = tick + 1
        end
    end)
    local make = gun.CreateProjectileAtMuzzle
    gun.CreateProjectileAtMuzzle = function(self, muzzle)
        local proj = make(self, muzzle)
        local shot = { tick = tick }
        table.insert(shots, shot)
        ForkThread(function()
            while proj and not proj:BeenDestroyed() do
                shot.down = table.copy(proj:GetPosition())
                WaitTicks(1)
            end
        end)
        return proj
    end
    return shots
end

local function near(shots, first, last, spot, r)
    local n = 0
    for i = first, last do
        if shots[i] and shots[i].down and flat(shots[i].down, spot) < r then n = n + 1 end
    end
    return n
end

ForkThread(function()
    WaitTicks(1)
    X, Z = site(90)
    for _, prop in GetReclaimablesInRect(Rect(X - 5, Z - 5, X + 95, Z + 95)) or {} do prop:Destroy() end
    local tank = place('uel0201', 5, 5)
    local gun = tank:GetWeapon(1)
    local bp = gun:GetBlueprint()
    local tries = bp.AttackGroundTries or 3
    local shots = log_shots(gun)
    local spot = at(5, 45)
    -- The scripts hear of a place as they do of a unit (exe 0x006dc9b0).
    local heard = {}
    for _, name in { 'OnGotTarget', 'OnLostTarget' } do
        local called = name
        gun[name] = function(self)
            table.insert(heard, called)
            return getmetatable(self)[called](self) -- the state it is in answers
        end
    end
    IssueAttack({ tank }, spot)
    WaitTicks(260)
    local away = flat(tank:GetPosition(), spot)
    gate.row(away < bp.MaxRadius and away > bp.MaxRadius * 0.6, 'the tank closed to ' .. away .. ', its range is ' .. bp.MaxRadius)
    local aim = gun:GetCurrentTargetPos()
    gate.row(aim and flat(aim, spot) < 0.01 and not gun:GetCurrentTarget(), 'its gun has the place and no unit')
    local n = table.getn(shots)
    gate.row(n > tries + 1, 'with nothing else to do it goes on shooting: ' .. n .. ' shots, ' .. tries .. ' tries')
    gate.row(near(shots, 1, n - 2, spot, 4) >= n - 3, near(shots, 1, n - 2, spot, 4) .. ' of the first ' .. (n - 2) .. ' came down by it')

    -- Two places and a move behind them.
    IssueClearCommands({ tank })
    WaitTicks(30)
    gate.row(not gun:WeaponHasTarget(), 'the place goes with the order')
    gate.row(heard[1] == 'OnGotTarget' and heard[table.getn(heard)] == 'OnLostTarget',
        'the weapon heard ' .. table.concat(heard, ', '))
    local before = table.getn(shots)
    local here = table.copy(tank:GetPosition())
    local one, two = { here[1] - 8, here[2], here[3] + 10 }, { here[1] + 8, here[2], here[3] + 10 }
    IssueAttack({ tank }, one)
    IssueAttack({ tank }, two)
    IssueMove({ tank }, at(45, 5))
    local furthest, moving, by_then = 0, false, nil
    for _ = 1, 1200 do
        WaitTicks(1)
        furthest = math.max(furthest, flat(tank:GetPosition(), here))
        local queue = tank:GetCommandQueue()
        if queue[1].commandType == 2 then moving = table.getn(queue) end
        if moving and queue[1].commandType == 10 and not by_then then by_then = table.getn(shots) end
        if table.getn(shots) > before + 4 * tries then break end
    end
    by_then = by_then or table.getn(shots)
    gate.row(by_then - before == 2 * tries, (by_then - before) .. ' shots at two places before the move, ' .. tries .. ' tries each')
    gate.row(near(shots, before + 1, before + tries, one, 4) == tries and near(shots, before + tries + 1, by_then, two, 4) == tries,
        'each place got its own')
    gate.row(furthest > 15, 'and it went on: ' .. furthest .. ' away')
    gate.row(moving == 3, 'both attacks wait behind the move: ' .. tostring(moving) .. ' orders')
    gate.row(near(shots, by_then + 1, by_then + tries, one, 4) >= tries - 1 and
        near(shots, by_then + tries + 1, by_then + 2 * tries, two, 4) >= tries - 1,
        'then it goes round: ' .. (table.getn(shots) - by_then) .. ' shots more')
    gate.row(table.getn(tank:GetCommandQueue()) == 2, 'with only the two attacks left: ' .. table.getn(tank:GetCommandQueue()))

    -- CannotAttackGround.
    local flak = place('ueb2104', 5, 80)
    local before_flak = table.getn(flak:GetCommandQueue())
    IssueAttack({ flak }, at(25, 80))
    WaitTicks(3)
    gate.row(flak:GetWeapon(1):GetBlueprint().CannotAttackGround and table.getn(flak:GetCommandQueue()) == before_flak,
        'an anti-air gun drops the order')

    -- What cannot walk drops an order out of its reach.
    local tower = place('ueb2101', 45, 60)
    local reach = tower:GetWeapon(1):GetBlueprint().MaxRadius
    IssueAttack({ tower }, at(45, 60 - reach - 20))
    WaitTicks(3)
    local far = table.getn(tower:GetCommandQueue())
    IssueAttack({ tower }, at(45, 60 - reach * 0.6))
    WaitTicks(3)
    gate.row(far == 0 and table.getn(tower:GetCommandQueue()) == 1, 'a tower dropped the order out of reach and kept the other')
    tower:Destroy()

    -- A gun slaved to the body: the unit turns until it bears on the place.
    local aurora = place('ual0201', 70, 45)
    local slaved = aurora:GetWeapon(1)
    local fired = log_shots(slaved)
    local behind = at(70, 45 - slaved:GetBlueprint().MaxRadius * 0.7)
    IssueAttack({ aurora }, behind)
    WaitTicks(120)
    gate.row(slaved:GetBlueprint().SlavedToBody and table.getn(fired) > 0, 'an Aurora with the place behind it shot ' .. table.getn(fired) .. ' times')
    gate.row(flat(aurora:GetPosition(), at(70, 45)) < 3 and near(fired, 1, 1, behind, 4) == 1, 'from where it stood, and by the place')
    aurora:Destroy()

    -- A bomber makes its run at the place and goes on when it has had enough.
    for _, kind in { 'uea0103', 'uea0304' } do
        local spot = at(45, 45)
        local bomber = CreateUnitHPR(kind, 'ARMY_1', spot[1], spot[2] + 18, spot[3] - 60, 0, 0, 0)
        local bay
        for i = 1, bomber:GetWeaponCount() do
            if bomber:GetWeapon(i):GetBlueprint().NeedToComputeBombDrop then bay = bomber:GetWeapon(i) end
        end
        local bombs = log_shots(bay)
        IssueAttack({ bomber }, spot)
        IssueMove({ bomber }, at(45, 200))
        local ticks = 0
        while bomber:GetCommandQueue()[1].commandType == 10 and ticks < 700 do
            WaitTicks(1)
            ticks = ticks + 1
        end
        WaitTicks(40)
        local n = table.getn(bombs)
        gate.row(n >= (bay:GetBlueprint().AttackGroundTries or 3) and near(bombs, 1, n - 1, spot, 6) == n - 1, kind .. ': ' .. near(bombs, 1, n, spot, 6) .. ' of ' .. n .. ' bombs came down by the place')
        -- The first weapon that may attack the ground counts the tries (exe
        -- 0x005dd890). FAF's strategic bombers have a stub of rate 0 there,
        -- which fires once, so their order goes on.
        local counts = bomber:GetWeapon(1):GetBlueprint().RateOfFire > 0
        gate.row((ticks < 700) == counts, 'its order ' .. (ticks < 700 and 'was done after ' .. ticks .. ' ticks' or 'goes on'))
        bomber:Destroy()
    end

    -- A script's own shots.
    local loose = place('uel0201', 20, 70)
    loose:SetFireState(1)
    local barrel = loose:GetWeapon(1)
    local shot = barrel:CreateProjectile(bp.RackBones[1].MuzzleBones[1])
    local vx, _, vz = shot:GetVelocity()
    local speed = math.sqrt(vx * vx + vz * vz)
    gate.row(speed > 0 and vz / speed > 0.99, 'one that never aimed shoots ahead: ' .. vx / speed .. ', ' .. vz / speed)
    local mark = at(38, 60)
    -- The turret has to turn there first (0x00637880).
    for _ = 1, 50 do
        barrel:SetTargetGround(mark)
        WaitTicks(1)
        if barrel.AimControl:OnTarget() then break end
    end
    shot = barrel:CreateProjectile(bp.RackBones[1].MuzzleBones[1])
    local told = shot:GetCurrentTargetPosition()
    gate.row(told and flat(told, mark) < 0.01, 'SetTargetGround is the target of the next shot')
    local down
    while not shot:BeenDestroyed() do
        down = table.copy(shot:GetPosition())
        WaitTicks(1)
    end
    gate.row(flat(down, mark) < 4, 'it came down ' .. flat(down, mark) .. ' from there')
    gate.done()
end)
