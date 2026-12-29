-- Who kills a unit gets the kill, and nobody else: a unit that is dead already is asked for
-- that before anything is written down (exe 0x006aeb4c).
gate.want = 5
gate.ticks = 1500

ForkThread(function()
    WaitTicks(1)
    local x, z = ArmyBrains[1]:GetArmyStartPos()
    x, z = x + 30, z + 30
    WaitTicks(5)
    local function place(id, army, dx, dz)
        return CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function credit(army) return ArmyBrains[army]:GetArmyStat('Enemies_Killed', 0).Value end
    local mine, theirs = place('uel0201', 'ARMY_1', -20, 0), place('uel0201', 'ARMY_2', -20, 10)
    for _, u in { mine, theirs } do
        u:SetCanTakeDamage(false)
        u:SetFireState(1)
    end
    local function die(first, second, dx)
        local victim, killed = place('uel0201', 'ARMY_2', dx, 0), 0
        victim:SetFireState(1)
        local shipped = victim.OnKilled
        victim.OnKilled = function(self, a, b, c)
            killed = killed + 1
            shipped(self, a, b, c)
        end
        WaitTicks(3)
        local before = { credit(1), credit(2) }
        victim:Kill(first, 'Normal', 0)
        WaitTicks(1)
        local there = not victim:BeenDestroyed()
        if there then
            DamageArea(second, victim:GetPosition(), 2, 10000, 'Normal', true)
            victim:Kill(second, 'Normal', 0)
        end
        for _ = 1, 400 do
            if victim:BeenDestroyed() then break end
            WaitTicks(1)
        end
        WaitTicks(1)
        return there and victim:BeenDestroyed() and killed == 1, credit(1) - before[1], credit(2) - before[2]
    end
    local ok, one, two = die(mine, theirs, 0)
    gate.row(ok, 'it is killed once, is hit again and goes')
    gate.row(one == 1 and two == 0, 'an enemy killed it, its own side hit the corpse: ' .. one .. ' and ' .. two)
    ok, one, two = die(theirs, mine, 15)
    gate.row(ok, 'and so is the other')
    gate.row(one == 0 and two == 0, 'its own side killed it, an enemy hit the corpse: ' .. one .. ' and ' .. two)
    ok, one, two = die(mine, nil, 30)
    gate.row(ok and one == 1, 'an enemy killed it, then nobody in particular: ' .. one)
    gate.done()
end)
