-- What hangs on a bone moves its own bones (Moho 0x10288756: every unit, in every tick), and
-- falls when it is let go, with the speed it had, unless the call says not to (DetachAll's and
-- DetachFrom's last argument, exe 0x006bfff0), as for what a factory has built. Products of
-- vanilla's Aeon and Seraphim factories come out of their pool so.
gate.want = 7
gate.ticks = 1500

ForkThread(function()
    WaitTicks(1)
    local x, z
    for zz = 60, 940, 10 do
        for xx = 60, 940, 10 do
            local good = true
            for dz = 0, 30, 5 do
                for dx = 0, 30, 5 do
                    local g = GetTerrainHeight(xx + dx, zz + dz)
                    good = good and GetSurfaceHeight(xx + dx, zz + dz) == g and math.abs(g - GetTerrainHeight(xx, zz)) < 0.3
                end
            end
            if good and not x then x, z = xx + 15, zz + 15 end
        end
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 15, z - 15, x + 15, z + 15)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local plane = CreateUnitHPR('uea0107', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    WaitTicks(5)
    local function above(unit)
        local p = unit:GetPosition()
        return p[2] - GetTerrainHeight(p[1], p[3])
    end
    local function hang()
        local tank = CreateUnitHPR('uel0201', 'ARMY_1', x + 8, GetSurfaceHeight(x + 8, z), z, 0, 0, 0)
        WaitTicks(2)
        tank:AttachBoneTo(-1, plane, 0)
        WaitTicks(3)
        return tank
    end

    local tank = hang()
    gate.row(above(tank) > 5, 'a tank hangs ' .. above(tank) .. ' above the ground')
    local slider = CreateSlider(tank, 'Turret')
    slider:SetGoal(0, 10, 0)
    slider:SetSpeed(10)
    local from = GetGameTick()
    WaitFor(slider)
    gate.row(math.abs(GetGameTick() - from - 10) <= 1, 'its turret goes up in ' .. (GetGameTick() - from) .. ' ticks meanwhile')
    slider:Destroy()

    plane:DetachAll(0)
    gate.row(tank:GetCurrentLayer() == 'Air', 'let go it is in the air')
    local ticks, last, down = 0, above(tank), true
    while tank:GetCurrentLayer() == 'Air' and ticks < 200 do
        WaitTicks(1)
        ticks = ticks + 1
        down = down and above(tank) <= last + 0.001
        last = above(tank)
    end
    gate.row(ticks > 3 and ticks < 200 and down, 'and falls for ' .. ticks .. ' ticks')
    WaitTicks(3)
    gate.row(not tank:IsDead() and tank:GetCurrentLayer() == 'Land' and math.abs(above(tank)) < 0.3, 'down to the ground')

    local other = hang()
    other:DetachFrom(true)
    WaitTicks(2)
    gate.row(math.abs(above(other)) < 0.3 and other:GetCurrentLayer() == 'Land', 'the other is put down at once')

    if tank.Blueprint == nil then -- vanilla: its Aeon factory makes a tank in a pool
        local factory = CreateUnitHPR('uab0101', 'ARMY_1', x - 8, GetSurfaceHeight(x - 8, z + 5), z + 5, 0, 0, 0)
        WaitTicks(5)
        ArmyBrains[1]:GiveResource('Mass', 1000)
        ArmyBrains[1]:GiveResource('Energy', 10000)
        IssueBuildFactory({ factory }, 'ual0201', 1)
        local lowest = 0
        for _ = 1, 100 do
            WaitTicks(1)
            for _, unit in GetUnitsInRect(Rect(x - 20, z - 8, x + 4, z + 17)) or {} do
                if unit:GetUnitId() == 'ual0201' and unit:GetFractionComplete() < 1 then
                    lowest = math.min(lowest, unit:GetPosition(0)[2] - unit:GetPosition()[2])
                end
            end
        end
        gate.row(lowest < -0.3, 'what the factory builds begins ' .. -lowest .. ' below the pad')
    else
        gate.row(true, 'vanilla only: the pool of the Aeon factory')
    end
    gate.done()
end)
