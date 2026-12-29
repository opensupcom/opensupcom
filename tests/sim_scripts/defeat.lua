-- A match from the death of the commanders to its end, for each victory mode (the test puts it
-- in the first line) and, in each, for all six Share modes at once: six armies lose together,
-- each with its own. The game's own victory module must say who has lost, by its own rule. What
-- is left of the army stands for as long as the script waits, 10 s in FAF and 20 s in vanilla.
-- Then FAF does what Share says; vanilla knows no such option and destroys everything. When the
-- last opponent is gone the scripts end the match, after their own delays.
local mode = rawget(_G, 'victory') or 'demoralization'
gate.want = ({ demoralization = 10, decapitation = 10, domination = 11, eradication = 11, sandbox = 2 })[mode]
gate.ticks = 3000

-- The module's thread has not run yet, so vanilla's still reads the option.
ScenarioInfo.Options.Victory = mode
local grace = rawget(import('/lua/SimUtils.lua'), 'EndGameGracePeriod')
local delay, to_the_end = 200, 180
if grace then
    import('/lua/sim/victorycondition/VictoryConditionSingleton.lua').GetSingleton():Destroy()
    local module = import('/lua/sim/victorycondition/VictoryConditionFactory.lua').GetVictoryConditionInstance(mode)
    module:StartMonitoring()
    delay = 10 * grace
    if mode ~= 'sandbox' then to_the_end = 10 * (module.DelayBeforeVictory + module.DelayBeforeGameEnds) end
end

local WINNER, KILLER = 1, 2
local victims = {
    { army = 3, share = 'ShareUntilDeath', 'ueb1101', 'uel0105', 'uel0201' },
    { army = 4, share = 'FullShare', 'urb1101', 'url0105', 'url0107' },
    { army = 5, share = 'PartialShare', 'uab1101', 'ual0105', 'ual0201' },
    { army = 6, share = 'TransferToKiller', 'ueb1105', 'uel0208', 'uel0202' },
    { army = 7, share = 'Defectors', 'urb1105', 'url0208', 'url0202' },
    { army = 8, share = 'CivilianDeserter', 'uab1105', 'ual0208', 'ual0202' },
}

local function alive(brain, category)
    local out = {}
    for _, unit in brain:GetListOfUnits(category, false) or {} do
        if not unit:IsDead() then table.insert(out, unit) end
    end
    return out
end
-- Which armies have a unit of this kind, as text: '4', or '' for nobody.
local function owners(bp)
    local out = ''
    for i, brain in ArmyBrains do
        for _ = 1, table.getn(alive(brain, categories[bp])) do out = out .. i end
    end
    return out
end
local function site()
    for z = 60, 900, 16 do
        for x = 60, 900, 16 do
            local good = table.getn(GetUnitsInRect(Rect(x - 100, z - 100, x + 160, z + 160)) or {}) == 0
            for d = 0, 60, 20 do
                good = good and GetSurfaceHeight(x + d, z + d) == GetTerrainHeight(x + d, z + d) and GetSurfaceHeight(x + d, z) == GetTerrainHeight(x + d, z)
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function defeated()
    local n = 0
    for _, v in victims do if ArmyBrains[v.army]:IsDefeated() then n = n + 1 end end
    return n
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
    local names, civilian = ListArmies(), ''
    for i, brain in ArmyBrains do
        if ArmyIsCivilian(i) and civilian == '' then civilian = tostring(i) end
        if i > 8 then for _, unit in alive(brain, categories.COMMAND) do unit:Destroy() end end
    end
    WaitTicks(30)
    local x, z = site()
    local killer = alive(ArmyBrains[KILLER], categories.COMMAND)[1]
    for row, v in victims do
        for _, w in victims do if v ~= w then SetAlliance(names[v.army], names[w.army], 'Ally') end end
        -- An ally with a commander keeps a player in the game in decapitation.
        SetAlliance(names[v.army], names[WINNER], mode == 'decapitation' and 'Enemy' or 'Ally')
        SetAlliance(names[v.army], names[KILLER], 'Enemy')
        for k = 1, 3 do
            local px, pz = x + 14 * k, z + 9 * row
            local unit = CreateUnitHPR(v[k], names[v.army], px, GetSurfaceHeight(px, pz), pz, 0, 0, 0)
            if k == 3 then unit:SetFireState(1) end
        end
        -- A name of its own: this Lua has one `v` for the whole loop.
        local mine, brain, shipped = v, ArmyBrains[v.army], ArmyBrains[v.army].OnDefeat
        brain.OnDefeat = function(self)
            mine.told = (mine.told or 0) + 1
            ScenarioInfo.Options.Share = mine.share
            return shipped(self)
        end
    end
    WaitTicks(5)
    local function kill(first, last)
        for _, v in victims do
            for k = first, last do for _, unit in alive(ArmyBrains[v.army], categories[v[k]]) do unit:Kill(killer, 'Normal', 1) end end
        end
    end

    -- In decapitation the killer is whoever got a commander of the team after the
    -- army's own, so this one's goes first.
    for _, first in { true, false } do
        for _, v in victims do
            if (v.share == 'TransferToKiller') == first then
                for _, acu in alive(ArmyBrains[v.army], categories.COMMAND) do acu:Kill(killer, 'Normal', 1) end
            end
        end
        WaitTicks(2)
    end
    local left = 1 -- the first of the three kinds that is left at the defeat
    local by_commander = mode == 'demoralization' or mode == 'decapitation'
    local t = ticks_until(70, function() return defeated() == 6 end)
    if by_commander then
        gate.row(t, mode .. ': six commanders die, and six armies have lost ' .. tostring(t) .. ' ticks later')
    else
        gate.row(defeated() == 0, mode .. ': six commanders die, and ' .. defeated() .. ' armies have lost')
    end
    if mode == 'sandbox' then
        killer:Kill()
        WaitTicks(400)
        local there = 0
        for _, v in victims do for k = 1, 3 do if owners(v[k]) == tostring(v.army) then there = there + 1 end end end
        gate.row(there == 18 and defeated() == 0 and not IsGameOver(), 'nor later: ' .. there .. ' of their 18 units are theirs, and the game goes on')
        gate.done()
        return
    end
    if not by_commander then
        if mode == 'domination' then
            left = 3
            kill(1, 2)
        else
            left = 4
            kill(1, 2)
            WaitTicks(70)
            if defeated() == 0 then kill(3, 3) end
        end
        t = ticks_until(70, function() return defeated() == 6 end)
        gate.row(t, 'then the last of ' .. (mode == 'domination' and 'their buildings and engineers' or 'their units') .. ', and ' .. defeated() .. ' have')
    end

    WaitTicks(delay - 15)
    local whole = 0
    for _, v in victims do
        for k = left, 3 do if owners(v[k]) == tostring(v.army) then whole = whole + 1 end end
    end
    gate.row(whole == 6 * (4 - left), 'what they have left stands for the ' .. delay / 10 .. ' s: ' .. whole .. ' units')
    WaitTicks(60)
    for _, v in victims do
        local to, text, good = '', '', v.told == 1
        if grace and v.share == 'TransferToKiller' then to = tostring(KILLER)
        elseif grace and v.share == 'CivilianDeserter' then to = civilian
        elseif grace and v.share == 'Defectors' then to = tostring(KILLER)
        elseif grace and v.share ~= 'ShareUntilDeath' and mode ~= 'decapitation' then to = tostring(WINNER) end
        for k = left, 3 do
            local want, have = to, owners(v[k])
            if v.share == 'PartialShare' and k == 3 then want = '' end
            -- Two enemies to go to, and FAF takes the better player.
            if mode == 'decapitation' and v.share == 'Defectors' and grace then good = good and (have == '1' or have == '2')
            else good = good and have == want end
            text = text .. ' ' .. v[k] .. '=' .. (have == '' and 'none' or have)
        end
        gate.row(good, v.share .. ':' .. (text == '' and ' nothing was left' or text))
    end

    -- The last opponent.
    for _, unit in alive(ArmyBrains[KILLER], categories.ALLUNITS) do unit:Kill() end
    local over = ticks_until(400, function() return IsGameOver() end)
    gate.row(over and over >= to_the_end - 5 and over <= to_the_end + 80, 'the last opponent dies, and the scripts end the match ' .. tostring(over) .. ' ticks later; they wait ' .. to_the_end)
    local told = {}
    for _, result in Sync.GameResult or {} do
        told[result[1]] = (told[result[1]] or '') .. string.gsub(result[2], ' .*', '')
    end
    local lost = 0
    for i = 2, 8 do if told[i] == 'defeat' then lost = lost + 1 end end
    gate.row(told[1] == 'victory' and lost == 7, 'told: ' .. tostring(told[1]) .. ' for one, defeat for ' .. lost)
    gate.done()
end)
