-- A tick is the orders of all units, then the threads of the scripts, then all that moves (exe
-- 0x00706909 to 0x0070691f, 0x007514db, 0x007514e6). So the thread that a script starts when a
-- factory begins a unit runs in that same tick, and the unit is there, also when the factory is
-- shot in that tick.
gate.want = 12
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
    local x, z = site(40)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 45, z + 45)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    ArmyBrains[1]:GiveResource('Mass', 4000)
    ArmyBrains[1]:GiveResource('Energy', 4000)
    for hall, tank in { ueb0101 = 'uel0201', uab0101 = 'ual0201', urb0101 = 'url0107', xsb0101 = 'xsl0201' } do
        local function factory(dx)
            return CreateUnitHPR(hall, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + 20), z + 20, 0, 0, 0)
        end
        -- The other one is younger, so that its turn comes later in the tick.
        local one, other = factory(10), factory(30)
        WaitTicks(10)
        local began, killed, ran, there
        local shipped = one.OnStartBuild
        one.OnStartBuild = function(self, unit, order)
            began = GetGameTick()
            shipped(self, unit, order)
            ForkThread(function()
                ran, there = GetGameTick(), not IsDestroyed(unit) and unit:GetUnitId() == tank
            end)
        end
        local shipped_too = other.OnStartBuild
        other.OnStartBuild = function(self, unit, order)
            shipped_too(self, unit, order)
            killed = GetGameTick()
            one:Kill()
        end
        IssueBuildFactory({ one, other }, tank, 1)
        for tick = 1, 60 do
            if ran and killed then break end
            WaitTicks(1)
        end
        WaitTicks(20)
        gate.row(began and killed == began and one:IsDead(), hall .. ' begins in tick ' .. tostring(began) .. ' and is killed in ' .. tostring(killed))
        gate.row(began and ran == began, hall .. ': the thread it started has its turn in tick ' .. tostring(ran))
        gate.row(there, hall .. ': and finds what is being built')
        if not IsDestroyed(one) then one:Destroy() end
        other:Destroy()
        WaitTicks(5)
        for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 45, z + 45)) or {} do
            if IsProp(prop) then prop:Destroy() end
        end
    end
    gate.done()
end)
