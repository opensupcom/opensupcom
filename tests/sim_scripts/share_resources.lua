-- brain:SetResourceSharing, which a lobby option, the diplomacy window and the AI set, sends an
-- army's overflow to its allies (exe 0x007796a2). An option by itself does nothing: nobody's
-- stores are put together.
gate.want = 4
gate.ticks = 1500

ForkThread(function()
    WaitTicks(1)
    local giver, taker = ArmyBrains[1], ArmyBrains[2]
    SetAlliance(1, 2, 'Ally')
    SetAlliance(2, 1, 'Ally')
    for _, brain in { giver, taker } do brain:GiveStorage('Energy', 100000) end
    for i = 1, 4 do
        CreateUnitHPR('ueb1101', 'ARMY_1', 100 + i * 8, GetSurfaceHeight(100 + i * 8, 100), 100, 0, 0, 0)
    end
    WaitTicks(5)
    giver:GiveResource('Energy', 1000000)
    WaitTicks(5)
    local cap = giver:GetEconomyStored('ENERGY')
    -- What each gains in so many ticks.
    local function gain(ticks)
        local g, t = giver:GetEconomyStored('ENERGY'), taker:GetEconomyStored('ENERGY')
        WaitTicks(ticks)
        return giver:GetEconomyStored('ENERGY') - g, taker:GetEconomyStored('ENERGY') - t
    end
    giver:SetResourceSharing(false)
    taker:SetResourceSharing(false)
    WaitTicks(2)
    local income = giver:GetEconomyIncome('ENERGY')
    local own = taker:GetEconomyIncome('ENERGY')
    local mine, theirs = gain(50)
    gate.row(cap >= 100000 and income > 0 and math.abs(mine) < 1, 'a full army makes ' .. income .. ' a tick and has no room for it')
    gate.row(math.abs(theirs - 50 * own) < income, 'its ally gets nothing of it: ' .. theirs)
    giver:SetResourceSharing(true)
    WaitTicks(2)
    mine, theirs = gain(50)
    gate.row(math.abs(mine) < 1 and math.abs(theirs - 50 * (own + income)) < 2 * income + 1,
        'when it shares its ally gets it: ' .. theirs .. ' in 50 ticks')
    giver:SetResourceSharing(false)
    WaitTicks(2)
    mine, theirs = gain(50)
    gate.row(math.abs(theirs - 50 * own) < income, 'and no more when it does not: ' .. theirs)
    gate.done()
end)
