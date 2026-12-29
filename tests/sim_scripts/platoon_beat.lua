-- When a platoon without units ends: at the beginning of the next beat, in its army's turn
-- and so before any thread of that beat (exe 0x007072a0, 0x007514c3, 0x007514d0). Whoever
-- was destroyed is in it to the end of the beat. FAF's platoons that go through states
-- live by both: after a wait they ask whether they are still there, and then take the
-- first of their units without another look.
gate.want = 14
gate.ticks = 1500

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

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local x, z = site(40)
    WaitTicks(20)
    local function engineer(dx, dz)
        return CreateUnitHPR('uel0105', 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- A platoon that writes down when it is told that it ends.
    local function platoon(units)
        local made = brain:MakePlatoon('', '')
        if units then brain:AssignUnitsToPlatoon(made, units, 'Support', 'None') end
        local shipped = made.OnDestroy
        made.OnDestroy = function(self)
            made.ended = (made.ended or 0) + 1
            made.ended_at = GetGameTick()
            return shipped(self)
        end
        return made
    end
    local function there(plat) return brain:PlatoonExists(plat) end

    -- What a platoon in states does each beat: is it there, then a thread for the next
    -- state, and that takes its first unit.
    local function states(plat)
        local seen = { looks = 0, without = 0, last = 0 }
        ForkThread(function()
            while there(plat) do
                ForkThread(function()
                    seen.looks = seen.looks + 1
                    seen.last = GetGameTick()
                    local unit = plat:GetPlatoonUnits()[1]
                    if not (unit and unit.GetPosition and unit:GetPosition()) then seen.without = seen.without + 1 end
                end)
                WaitTicks(1)
            end
        end)
        return seen
    end

    -- Destroyed by a thread, with a thread that looks before and one that looks after it.
    local eng = engineer(5, 5)
    local plat = platoon({ eng })
    local before = states(plat)
    WaitTicks(5)
    local after
    ForkThread(function() after = states(plat) end)
    local tick = GetGameTick()
    eng:Destroy()
    gate.row(there(plat) and table.getn(plat:GetPlatoonUnits()) == 1, 'one that is destroyed is still in its platoon')
    WaitTicks(1)
    gate.row(GetGameTick() == tick + 1 and not there(plat), 'in the next beat the platoon is gone before a thread runs')
    gate.row(plat.ended == 1 and plat.ended_at == tick + 1, 'and was told so once, in that beat: ' ..
        repr(plat.ended_at) .. ' after ' .. tick)
    WaitTicks(3)
    gate.row(before.looks > 3 and before.without == 0 and before.last == tick, 'a thread that was there before finds it with a unit or not at all: ' ..
        before.looks .. ' looks, ' .. before.without .. ' without')
    gate.row(after.looks == 1 and after.without == 0, 'so does one from the same beat')

    -- Killed: it is dead for some time before its script has it destroyed.
    eng = engineer(15, 5)
    plat = platoon({ eng })
    local seen = states(plat)
    WaitTicks(5)
    tick = GetGameTick()
    eng:Kill()
    WaitTicks(1)
    gate.row(there(plat) and eng:IsDead(), 'a dead one is in it as long as it is there')
    for _ = 1, 600 do
        if not there(plat) then break end
        WaitTicks(1)
    end
    gate.row(not there(plat) and seen.looks > 5 and seen.without == 0, 'and no state begins without a unit: ' .. seen.looks ..
        ' looks, ' .. seen.without .. ' without')

    -- Taken away by a thread of the same beat, it has none until the beat is over.
    eng = engineer(25, 5)
    plat = platoon({ eng })
    WaitTicks(2)
    local other = platoon({ eng })
    gate.row(there(plat) and table.getn(plat:GetPlatoonUnits()) == 0 and table.getn(other:GetPlatoonUnits()) == 1,
        'one whose unit was taken is there and empty for the rest of the beat')
    WaitTicks(1)
    gate.row(not there(plat) and there(other), 'and gone in the next')

    -- So one way is left in which a state begins without a unit, and the scripts take it: FAF's
    -- manager gives an engineer that somebody has mended to a new platoon, at work or not.
    eng = engineer(25, 15)
    plat = platoon({ eng })
    seen = states(plat)
    WaitTicks(5)
    tick = GetGameTick()
    brain:AssignUnitsToPlatoon(platoon(), { eng }, 'Support', 'None')
    WaitTicks(3)
    gate.row(seen.without == 1 and seen.last == tick, 'a state that began in that beat has none: ' .. seen.looks .. ' looks, ' ..
        seen.without .. ' without, the last ' .. seen.last - tick .. ' beats after')

    -- Nobody fills it.
    plat = platoon()
    local named = platoon()
    named:UniquelyNamePlatoon('TheEmptyOne')
    gate.row(there(plat), 'an empty one is there in the beat it is made in')
    WaitTicks(1)
    gate.row(not there(plat), 'and not in the next')
    WaitTicks(40)
    gate.row(there(named), 'but one with a unique name stays')

    -- An army's turn ends its platoons before it grants (0x00706838, 0x00706844): by then what
    -- was granted for the last beat is used, and nobody who stops asking gets it back. For a
    -- thread, which comes after the grants, it is there.
    local hall = CreateUnitHPR('ueb0101', 'ARMY_1', x + 30, GetSurfaceHeight(x + 30, z + 25), z + 25, 0, 0, 0)
    brain:GiveResource('MASS', 500)
    brain:GiveResource('ENERGY', 2000)
    IssueBuildFactory({ hall }, 'uel0201', 3)
    for _ = 1, 100 do
        if hall.UnitBeingBuilt and hall.UnitBeingBuilt:GetFractionComplete() > 0 then break end
        WaitTicks(1)
    end
    -- What is paid back is income of the army's next turn.
    local usual = brain:GetEconomyIncome('MASS')
    local function pay_back()
        hall:SetConsumptionActive(false)
        hall:SetConsumptionActive(true)
    end
    eng = engineer(5, 15)
    plat = platoon({ eng })
    local shipped, ended = plat.OnDestroy, 0
    plat.OnDestroy = function(self)
        ended = ended + 1
        pay_back()
        return shipped(self)
    end
    WaitTicks(3)
    eng:Destroy()
    WaitTicks(2)
    local back = brain:GetEconomyIncome('MASS') - usual
    pay_back()
    WaitTicks(1)
    local thread = brain:GetEconomyIncome('MASS') - usual
    gate.row(ended == 1 and math.abs(back) < 0.001 and thread > 0.1, 'a job switched off as a platoon ends pays back ' .. tostring(back)
        .. ', by a thread of that beat ' .. thread)
    gate.done()
end)
