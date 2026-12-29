-- Who has lost is the game's own victory module's business, and nobody else's. In FAF's
-- `decapitation` a player without a commander plays on for as long as an ally has one.
-- Vanilla's module takes the player out at once; the army stands for the 20 s that its script
-- waits, and its walls longer. Then the other team wins, and the scripts end the game.
gate.want = 7
gate.ticks = 2000

local faf = rawget(import('/lua/SimUtils.lua'), 'EndGameGracePeriod')

local function place(army, bp, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
-- Dry ground with nobody near.
local function site()
    for z = 48, 976, 16 do
        for x = 48, 976, 16 do
            if GetSurfaceHeight(x, z) == GetTerrainHeight(x, z)
                and table.getn(GetUnitsInRect(Rect(x - 100, z - 100, x + 100, z + 100)) or {}) == 0 then
                return x, z
            end
        end
    end
    error('no site')
end
local function kill_commanders(brain)
    for _, acu in brain:GetListOfUnits(categories.COMMAND, false) do acu:Kill() end
end
-- Ticks until the test says yes; nil if it never did.
local function ticks_until(limit, yes)
    for t = 0, limit do
        if yes() then return t end
        WaitTicks(1)
    end
end

ForkThread(function()
    WaitTicks(1)
    local names, brains = ListArmies(), ArmyBrains
    SetAlliance(names[1], names[2], 'Ally')
    SetAlliance(names[3], names[4], 'Ally')
    for i, brain in brains do
        brain.RequestingAlliedVictory = true
        if i > 4 then
            for _, acu in brain:GetListOfUnits(categories.COMMAND, false) do acu:Destroy() end
        end
    end
    if faf then
        import('/lua/sim/victorycondition/VictoryConditionSingleton.lua').GetSingleton():Destroy()
        import('/lua/sim/victorycondition/VictoryConditionFactory.lua').GetVictoryConditionInstance('decapitation'):StartMonitoring()
    end
    WaitTicks(60)
    local x, z = site()
    local plant, wall = place(names[4], 'ueb1101', x, z), place(names[4], 'ueb5101', x + 10, z)
    WaitTicks(5)

    kill_commanders(brains[4])
    local out = ticks_until(60, function() return brains[4]:IsDefeated() end)
    if faf then
        gate.row(not out, 'its ally has a commander: the player is not defeated')
        WaitTicks(100)
        gate.row(not plant:IsDead() and not wall:IsDead(), 'and keeps its army')
    else
        gate.row(out, 'the player is defeated ' .. tostring(out) .. ' ticks after its commander died')
        local stood = ticks_until(260, function() return plant:IsDead() end)
        gate.row(stood and stood >= 195 and stood <= 205 and not wall:IsDead(),
            'its building stands for ' .. tostring(stood) .. ' ticks more, its wall for good')
    end
    gate.row(not IsGameOver(), 'the game goes on')

    kill_commanders(brains[3])
    out = ticks_until(60, function() return brains[3]:IsDefeated() end)
    gate.row(out and brains[4]:IsDefeated(), 'the last commander of the team dies: both are defeated')
    local over = ticks_until(300, function() return IsGameOver() end)
    gate.row(over, 'the scripts end the game after ' .. tostring(over) .. ' ticks')
    local told = {}
    for _, result in Sync.GameResult or {} do
        if result[1] <= 4 then told[result[1]] = (told[result[1]] or '') .. string.gsub(result[2], ' .*', '') end
    end
    gate.row(told[1] == 'victory' and told[2] == 'victory', 'told of the winners: ' .. tostring(told[1]) .. ', ' .. tostring(told[2]))
    gate.row(told[3] == 'defeat' and told[4] == 'defeat', 'told of the losers: ' .. tostring(told[3]) .. ', ' .. tostring(told[4]))
    gate.done()
end)
