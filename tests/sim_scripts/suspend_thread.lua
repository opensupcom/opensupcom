-- A suspended thread sleeps, and only ResumeThread wakes it. FAF puts every full shield's
-- RegenThread to sleep that way; the thread calls UpdateShieldRatio each time it runs, which is
-- what is counted here.
gate.want = 4
ForkThread(function()
    WaitTicks(1)
    local woke, handle = 0, nil
    local sleeper = ForkThread(function()
        handle = CurrentThread()
        while true do
            SuspendCurrentThread()
            woke = woke + 1
        end
    end)
    WaitTicks(21)
    gate.row(handle == sleeper, 'CurrentThread() is the thread ForkThread returned')
    gate.row(woke == 0, 'suspended for 20 ticks, woke ' .. woke .. ' times')
    ResumeThread(sleeper)
    WaitTicks(21)
    gate.row(woke == 1, 'resumed once, woke ' .. woke .. ' times')
    local start = GetGameTick()
    local waiter = ForkThread(function()
        WaitTicks(500)
        waiter_ticks = GetGameTick() - start
    end)
    rawset(_G, 'waiter_ticks', false)
    WaitTicks(5)
    ResumeThread(waiter)
    WaitTicks(2)
    gate.row(waiter_ticks and waiter_ticks < 10,
        'ResumeThread ended a 500-tick wait after ' .. tostring(waiter_ticks) .. ' ticks')

    local unit = CreateUnitHPR('ueb4202', 'ARMY_1', 512, GetSurfaceHeight(512, 512), 512, 0, 0, 0)
    WaitTicks(60)
    local shield = unit.MyShield
    if shield.RegenThreadSuspended ~= nil then
        gate.want = 6
        local runs = 0
        local original = shield.UpdateShieldRatio
        shield.UpdateShieldRatio = function(self, ratio)
            runs = runs + 1
            return original(self, ratio)
        end
        WaitTicks(51)
        gate.row(shield:GetHealth() == shield:GetMaxHealth() and runs == 0,
            'a full shield ran its RegenThread ' .. runs .. ' times in 50 ticks')
        Damage(nil, shield:GetPosition(), shield, 0.5 * shield:GetMaxHealth(), 'Normal')
        local hurt = shield:GetHealth()
        WaitSeconds(shield.RegenStartTime + 5)
        gate.row(hurt < shield:GetMaxHealth() and shield:GetHealth() > hurt and runs > 0,
            'damage woke it: health ' .. hurt .. ' -> ' .. shield:GetHealth())
    end
    gate.done()
end)
