-- The order of a tick, as a script can see it. In the original first the weapons of all armies have
-- their turn, then the orders of all units, then the threads of the scripts, then all that moves
-- (exe 0x007514c3 to 0x007514e6). Before the weapons an army is granted what it asked for in the
-- tick before. Each part goes on until its list is empty (0x00409ac0): what a
-- weapon, an order or a thread starts still runs in the same tick, and what a hit starts in the next.
--
-- Each row says what the original does. Those in `not_yet` ours does not do yet. Such a row is red
-- when ours does do it, or when what it asks about has not happened: whoever mends one takes its
-- name out here.
local not_yet = {
    got_target = true, shot = true, target_there = true, looks_after_firing = true,
    order_waits = true, product_moves = true, finished = true, stop_build = true,
    start_reclaim = true, stop_reclaim = true, boarded = true, chain = true, granted = true,
}
gate.want = 15
gate.ticks = 3500

local function row(name, happened, as_in_the_original, text)
    if not_yet[name] then
        gate.row(happened and not as_in_the_original, 'not yet: ' .. text)
    else
        gate.row(happened and as_in_the_original, 'holds: ' .. text)
    end
end

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

-- Hears the next call of a method of this one object, whatever state the object is in by then.
local function listen(object, method, heard)
    object[method] = function(self, a, b, c)
        object[method] = nil
        heard(self, a, b, c)
        return self[method](self, a, b, c)
    end
end

-- The tick of the next call, and that of a thread which is started in it.
local function watch(object, method, in_the_call, in_the_thread)
    local seen = {}
    listen(object, method, function()
        seen.called = GetGameTick()
        if in_the_call then in_the_call() end
        ForkThread(function()
            seen.ran = GetGameTick()
            if in_the_thread then in_the_thread() end
        end)
    end)
    return seen
end

local function within(ticks, test)
    for _ = 1, ticks do
        if test() then return true end
        WaitTicks(1)
    end
end

local function at_once(name, what, seen)
    row(name, seen.ran, seen.ran == seen.called,
        what .. ' is called in tick ' .. tostring(seen.called) .. ', and a thread that it starts runs in ' .. tostring(seen.ran))
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(64)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 69, z + 69)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    ArmyBrains[1]:GiveResource('Mass', 4000)
    ArmyBrains[1]:GiveResource('Energy', 4000)
    local function place(id, army, dx, dz)
        return CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end

    -- A gun: it finds a target, fires, and hits it. What the hit is worth to the army is in its
    -- storage when the threads have their turn again.
    ArmyBrains[1]:GiveStorage('Energy', 5000)
    local before, after
    local function stored() return ArmyBrains[1]:GetEconomyStored('ENERGY') end
    local tower = place('ueb2101', 'ARMY_1', 10, 10)
    WaitTicks(15)
    local gun = tower:GetWeapon(1)
    local got, fired, made, hit = watch(gun, 'OnGotTarget')
    listen(gun, 'OnFire', function() fired = GetGameTick() end)
    listen(gun, 'CreateProjectileAtMuzzle', function() made = GetGameTick() end)
    listen(gun, 'CreateProjectile', function(self)
        local create = self.CreateProjectile
        self.CreateProjectile = function(it, bone)
            it.CreateProjectile = nil
            local shell = create(it, bone)
            hit = watch(shell, 'OnImpact', function()
                before = stored()
                ArmyBrains[1]:GiveResource('Energy', 300)
            end, function() after = stored() end)
            return shell
        end
    end)
    local tank = place('url0107', 'ARMY_2', 10, 24)
    tank:SetCanBeKilled(false)
    within(200, function() return hit and hit.ran end)
    at_once('got_target', 'OnGotTarget', got)
    row('shot', made, made == fired, 'a gun fires in tick ' .. tostring(fired) .. ', and its script makes the shot in ' .. tostring(made))
    row('hit', hit and hit.ran, hit and hit.ran == hit.called + 1,
        'a shot hits in tick ' .. tostring(hit and hit.called) .. ', and a thread that this starts runs in ' .. tostring(hit and hit.ran))

    row('granted', after, after and after >= before + 300,
        'what an army gets in a tick is there for the threads of the next: ' .. tostring(before) .. ' and then ' .. tostring(after))

    -- Again, and the target is destroyed in the tick the gun fires in. It goes at the end of the tick.
    local asked, there
    listen(gun, 'OnFire', function()
        tank:Destroy()
        listen(gun, 'CreateProjectileAtMuzzle', function(self) asked, there = true, self:GetCurrentTarget() == tank end)
    end)
    within(200, function() return asked end)
    row('target_there', asked, there, 'what is destroyed in the tick a gun fires at it is there for the script that makes the shot: ' .. tostring(there))
    tower:Destroy()
    WaitTicks(5)

    -- Missiles without a turret: nothing has to turn before they fire.
    gate.watch(x + 10, z + 40, 30)
    local rack = place('ual0111', 'ARMY_1', 10, 10)
    WaitTicks(60)
    local launcher = rack:GetWeapon(1)
    local found = watch(launcher, 'OnGotTarget')
    fired = nil
    listen(launcher, 'OnFire', function() fired = GetGameTick() end)
    tank = place('url0107', 'ARMY_2', 10, 45)
    tank:SetCanBeKilled(false)
    within(200, function() return fired and found.called end)
    row('looks_after_firing', fired and found.called, fired and found.called and fired > found.called,
        'a gun without a turret finds a target in tick ' .. tostring(found.called) .. ' and fires in ' .. tostring(fired))
    rack:Destroy()
    tank:Destroy()
    WaitTicks(5)

    -- A factory: its order, what it makes, and the end of the work.
    local hall = place('ueb0101', 'ARMY_1', 32, 32)
    WaitTicks(10)
    local began, turned, finished = watch(hall, 'OnStartBuild')
    listen(hall, 'OnStartBuild', function(self, product, order)
        began.called = GetGameTick()
        finished = watch(product, 'OnStopBeingBuilt')
        local rotator = CreateRotator(product, 0, 'y', nil, 100, 0, 100)
        ForkThread(function()
            began.ran = GetGameTick()
            WaitTicks(1)
            turned = rotator:GetCurrentAngle()
            rotator:Destroy()
        end)
    end)
    local stopped = watch(hall, 'OnStopBuild')
    IssueBuildFactory({ hall }, 'uel0201', 1)
    local ordered = GetGameTick()
    within(900, function() return stopped.ran and finished and finished.ran end)
    row('order_waits', began.called, began.called == ordered + 1,
        'a thread orders in tick ' .. ordered .. ', and the factory begins in ' .. tostring(began.called))
    at_once('start_build', 'OnStartBuild', began)
    row('product_moves', turned, turned and turned ~= 0,
        'what is begun in a tick has a turn in it: a tick later a rotator on it stands at ' .. tostring(turned))
    at_once('finished', 'OnStopBeingBuilt', finished or {})
    at_once('stop_build', 'OnStopBuild', stopped)
    WaitTicks(60)

    -- An engineer that takes a building apart.
    local mule, heap = place('uel0105', 'ARMY_1', 10, 54), place('ueb5101', 'ARMY_1', 13, 54)
    WaitTicks(10)
    local starts, stops = watch(mule, 'OnStartReclaim'), watch(mule, 'OnStopReclaim')
    IssueReclaim({ mule }, heap)
    within(300, function() return stops.ran end)
    at_once('start_reclaim', 'OnStartReclaim', starts)
    at_once('stop_reclaim', 'OnStopReclaim', stops)

    -- A transport and who boards it.
    local ship, guest = place('uea0107', 'ARMY_1', 52, 10), place('uel0201', 'ARMY_1', 52, 14)
    WaitTicks(10)
    local boarded = watch(ship, 'OnTransportAttach')
    IssueTransportLoad({ guest }, ship)
    within(600, function() return boarded.ran end)
    at_once('boarded', 'OnTransportAttach', boarded)

    -- Threads that start threads.
    local first, last = GetGameTick()
    local function chain(left)
        if left == 0 then last = GetGameTick() else ForkThread(chain, left - 1) end
    end
    chain(20)
    within(20, function() return last end)
    row('chain', last, last == first, 'the last of twenty threads, each started by the one before, runs ' .. tostring(last and last - first) .. ' ticks after the first')
    gate.done()
end)
