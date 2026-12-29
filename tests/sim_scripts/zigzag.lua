-- A missile zigzags by steering for a place beside its way to the target, one second of flight
-- at its MaxSpeed ahead: up to MaxZigZag to each side, drawn anew every ZigZagFrequency
-- seconds. It is its turn rate that takes it there. Every projectile of the mounted game that
-- zigzags and homes, with the zigzag and the speed of its blueprint: once unable to turn and
-- twice able to. Its script's threads are ended, for they change all of this on the way.
gate.want = 4
gate.ticks = 6000

ForkThread(function()
    WaitTicks(1)
    local x, z = ScenarioInfo.size[1] * 0.25, ScenarioInfo.size[2] * 0.5
    local high = GetSurfaceHeight(x, z) + 150
    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and string.find(id, '_proj.bp$') then
            local p = bp.Physics or {}
            if (p.MaxZigZag or 0) > 0 and (p.ZigZagFrequency or 0) > 0 and p.TrackTarget and (p.MaxSpeed or 0) > 0 then
                table.insert(ids, id)
            end
        end
    end
    table.sort(ids)
    local owner = CreateUnitHPR('uel0001', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    local LONG = 200
    local from = { unpack(owner:GetPosition()) }
    local stiff, crooked, straight, late, over, turns, flying = 0, 0, 0, 0, 0, 0, 0
    local function fly(id, p, rate)
        local goal = { from[1] + LONG, high, from[3] }
        local shot = gate.send(owner, id, goal, 0, high - from[2], 0, 1, 0, 0)
        shot.Trash:Destroy()
        shot:SetCollision(false)
        shot:SetLifetime(120)
        shot:SetDestroyOnWater(false)
        shot:StayUnderwater(false)
        shot:ChangeDetonateAboveHeight(0)
        shot:ChangeDetonateBelowHeight(0)
        shot:ChangeMaxZigZag(p.MaxZigZag)
        shot:ChangeZigZagFrequency(p.ZigZagFrequency)
        shot:SetMaxSpeed(p.MaxSpeed)
        shot:SetAcceleration(p.MaxSpeed * 4) -- a turn costs speed
        shot:SetVelocity(p.MaxSpeed, 0, 0)
        shot:SetTurnRate(rate)
        shot:SetNewTargetGround(goal)
        shot:TrackTarget(true)
        local at = { unpack(shot:GetPosition()) }
        local aside, widest, nearest = 0, 0, LONG
        for tick = 1, 600 do
            WaitTicks(1)
            if shot:BeenDestroyed() then break end
            local now = { unpack(shot:GetPosition()) }
            local way, to = VDist3(now, at), VDist3(goal, at)
            if way < 0.001 then break end
            aside = math.max(aside, VDist2(now[2], now[3], high, goal[3]))
            local c = ((now[1] - at[1]) * (goal[1] - at[1]) + (now[2] - at[2]) * (goal[2] - at[2])
                + (now[3] - at[3]) * (goal[3] - at[3])) / (way * to)
            if to > math.max(5, 2 * way) then widest = math.max(widest, math.acos(math.min(1, c))) end
            nearest = math.min(nearest, VDist3(goal, now))
            if now[1] > goal[1] or nearest < way then break end
            at = now
        end
        if not shot:BeenDestroyed() then shot:Destroy() end
        if rate == 0 then
            stiff = stiff + 1
            if aside > 0.01 then
                crooked = crooked + 1
                LOG(string.format('  %s cannot turn and gets %.2f beside its way', id, aside))
            end
        else
            turns = turns + 1
            -- The corner of what is drawn from, one second ahead.
            local most = math.asin(math.min(1, math.sqrt(3) * p.MaxZigZag / p.MaxSpeed))
            LOG(string.format('  %s points %.1f degrees beside its target at most, its blueprint allows %.1f; it gets %.1f off its way and within %.2f',
                id, math.deg(widest), math.deg(most), aside, nearest))
            if widest > most + 0.02 then over = over + 1 end
            if widest < most * 0.2 then straight = straight + 1 end
            if nearest > p.MaxSpeed * 0.1 + 1 then late = late + 1 end
        end
        flying = flying - 1
    end
    for _, id in ids do
        for _, rate in { 0, 360, 360 } do
            flying = flying + 1
            ForkThread(fly, id, __blueprints[id].Physics, rate)
        end
    end
    while flying > 0 do WaitTicks(1) end
    owner:Destroy()
    gate.row(stiff >= 5 and crooked == 0, stiff .. ' missiles that cannot turn: ' .. crooked .. ' do not fly straight')
    gate.row(turns > 0 and over == 0, turns .. ' that can: ' .. over .. ' point further beside their target than their blueprint allows')
    gate.row(turns > 0 and straight == 0, straight .. ' of them do not zigzag')
    gate.row(turns > 0 and late == 0, late .. ' of them do not arrive')
    gate.done()
end)
