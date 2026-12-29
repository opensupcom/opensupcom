-- A rotator turns a bone, and with it what hangs on it: dishes, domes, the arms of
-- a factory. To a goal at its speed, and whoever waits for it waits that long; or
-- on and on at a target speed.
gate.want = 6
gate.ticks = 600

ForkThread(function()
    WaitTicks(60)
    local at = ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local unit = CreateUnitHPR('uel0001', 'ARMY_1', at[1] + 15, at[2], at[3] + 15, 0, 0, 0)
    WaitTicks(20)
    -- Which way the gun points from the body, in degrees.
    local function bearing()
        local body, gun = unit:GetPosition('Torso'), unit:GetPosition('Right_Arm_Muzzle')
        return math.deg(math.atan2(gun[1] - body[1], gun[3] - body[3]))
    end
    local function turned(from, to)
        local by = math.mod(to - from + 720, 360)
        return by > 180 and by - 360 or by
    end
    local function lasts(what)
        local from = GetGameTick()
        WaitFor(what)
        return GetGameTick() - from
    end
    local rest = bearing()
    local rotator = CreateRotator(unit, 'Torso', 'y', 90, 60)
    local ticks = lasts(rotator)
    gate.row(math.abs(ticks - 15) <= 1 and math.abs(rotator:GetCurrentAngle() - 90) < 0.1,
        '90 degrees at 60 a second are waited for ' .. ticks .. ' ticks')
    WaitTicks(1)
    gate.row(math.abs(math.abs(turned(rest, bearing())) - 90) < 3, 'the gun has turned with the body by ' .. turned(rest, bearing()))
    rotator:SetGoal(0)
    ticks = lasts(rotator)
    WaitTicks(1)
    gate.row(math.abs(ticks - 15) <= 1 and math.abs(turned(rest, bearing())) < 1, 'and back in ' .. ticks)

    rotator:Destroy()
    local spinner = CreateRotator(unit, 'Torso', 'y')
    spinner:SetTargetSpeed(45)
    WaitTicks(20)
    local angle, from = spinner:GetCurrentAngle(), bearing()
    gate.row(math.abs(angle - 90) <= 9, 'at 45 a second it has turned by ' .. angle .. ' after two')
    WaitTicks(10)
    gate.row(math.abs(math.abs(turned(from, bearing())) - 45) < 6, 'and the gun with it, by ' .. turned(from, bearing()) .. ' in the next')
    spinner:SetTargetSpeed(0)
    WaitTicks(2)
    angle = spinner:GetCurrentAngle()
    WaitTicks(10)
    gate.row(spinner:GetCurrentAngle() == angle, 'and stops')
    gate.done()
end)
