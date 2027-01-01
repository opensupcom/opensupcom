-- The small habits of a turret. The script hears OnStartTracking when its yaw has some way to
-- go and OnStopTracking when it is there (exe 0x0063744f, 0x00637494); both games' handler
-- leaves a building's gun pointing then. Another gun goes back to rest its TargetCheckInterval
-- after it lost its target, and one that is stunned stays as it is (0x00637930). Angles are
-- radians, and a turn speed of zero is no turning at all.
gate.want = 8
gate.ticks = 2000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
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
    local x, z = site(48)
    local function place(bp, army, dx, dz)
        local unit = CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        if army == 'ARMY_2' then unit:SetCanTakeDamage(false) end
        return unit
    end
    -- The bearing of the barrel, in radians.
    local function bearing(unit, gun)
        local ax, _, az = unit:GetBoneDirection(gun:GetBlueprint().RackBones[1].MuzzleBones[1])
        return math.atan2(ax, az)
    end
    -- A gun that looks at a target to its side; when the target is gone, the
    -- ticks from the script's OnLostTarget until the barrel moves (200: never).
    local function watch(id)
        local unit = place(id, 'ARMY_1', 24, 24)
        if unit:GetBlueprint().Physics.MotionType ~= 'RULEUMT_None' then unit:SetImmobile(true) end
        local gun = unit:GetWeapon(1)
        local starts, stops, who, lost = 0, 0, nil, false
        local start, stop, lose = gun.OnStartTracking, gun.OnStopTracking, gun.OnLostTarget
        gun.OnStartTracking = function(self, label) starts = starts + 1 who = label return start(self, label) end
        gun.OnStopTracking = function(self, label) stops = stops + 1 return stop(self, label) end
        gun.OnLostTarget = function(self) lost = true return lose(self) end
        local interval = gun:GetBlueprint().TargetCheckInterval or 3
        local h = bearing(unit, gun)
        local target = place('ueb1101', 'ARMY_2', 24 + 14 * math.cos(h), 24 - 14 * math.sin(h))
        WaitTicks(60)
        local aimed, heard = bearing(unit, gun), stops
        target:Destroy()
        for _ = 1, 60 do
            if lost then break end
            WaitTicks(1)
        end
        local n = 0
        while n < 200 and math.abs(bearing(unit, gun) - aimed) < 0.001 do
            WaitTicks(1)
            n = n + 1
        end
        unit:Destroy()
        WaitTicks(2)
        return starts, heard, who, lost and n or -1, interval
    end

    local starts, stops, who, waits, interval = watch('uel0201')
    gate.row(starts > 0 and stops > 0 and stops <= starts and type(who) == 'string',
        'a tank\'s script hears that its turret starts (' .. starts .. ') and stops (' .. stops .. '), by the name of ' .. tostring(who))
    local due = math.max(1, math.floor(interval * 10 + 0.5))
    gate.row(math.abs(waits - due) <= 2 and math.abs(due - 20) > 4,
        'without a target it goes back to rest after ' .. waits .. ' ticks, its interval is ' .. due)
    starts, stops, who, waits = watch('ueb2101')
    gate.row(starts > 0 and stops > 0, 'a tower\'s hears so too: ' .. starts .. ' and ' .. stops)
    gate.row(waits == 200, 'and its gun stays where it points: ' .. waits)

    local tank, prey = place('uel0201', 'ARMY_1', 24, 24), place('ueb1101', 'ARMY_2', 38, 24)
    tank:SetImmobile(true)
    WaitTicks(60)
    local before = bearing(tank, tank:GetWeapon(1))
    tank:SetStunned(due / 10 + 3)
    WaitTicks(due + 25)
    local after = bearing(tank, tank:GetWeapon(1))
    gate.row(tank:IsStunned() and math.abs(before) > 1 and math.abs(after - before) < 0.001,
        'stunned for longer than that it still points to ' .. after .. ', as before to ' .. before)
    tank:Destroy()
    prey:Destroy()

    local tower = place('ueb2101', 'ARMY_1', 24, 24)
    local gun = tower:GetWeapon(1)
    local aim = gun.AimControl
    aim:SetResetPoseTime(1000)
    aim:SetHeadingPitch(1, 0.25)
    WaitTicks(2)
    local h, p = aim:GetHeadingPitch()
    gate.row(math.abs(h - 1) < 0.01 and math.abs(p - 0.25) < 0.01, 'set to 1 and 0.25 it says ' .. h .. ' and ' .. p)
    gate.row(math.abs(bearing(tower, gun) - tower:GetHeading() - 1) < 0.02, 'and the barrel stands at ' .. bearing(tower, gun) - tower:GetHeading())

    -- No yaw speed: no yaw, whatever there is to shoot at.
    aim:SetFiringArc(-180, 180, 0, -90, 90, 90)
    place('ueb1101', 'ARMY_2', 24, 10)
    local had
    for _ = 1, 40 do
        WaitTicks(1)
        had = had or gun:GetCurrentTarget() ~= nil
    end
    h = aim:GetHeadingPitch()
    gate.row(had and math.abs(h - 1) < 0.01, 'at a turn speed of 0 it stays at ' .. h)
    gate.done()
end)
