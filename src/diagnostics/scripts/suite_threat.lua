-- What the AI asks about threats and gives as orders, with the two commanders of a match. C++
-- reads the two numbers when it has run long enough.
local function failed(what)
    __osc_threat_checks = __osc_threat_checks + 1
    __osc_threat_fails = __osc_threat_fails + 1
    LOG('THREAT TEST FAILED: ' .. what)
end

ForkThread(function()
    WaitTicks(65) -- the map of threats is made every 30 ticks
    __osc_threat_checks = 0
    __osc_threat_fails = 0

    local brain1 = ArmyBrains[1]
    local brain2 = ArmyBrains[2]
    if not brain1 or not brain2 then
        failed('missing brains')
        return
    end

    local catCmd = ParseEntityCategory('COMMAND')
    local units1 = brain1:GetListOfUnits(catCmd, true)
    local units2 = brain2:GetListOfUnits(catCmd, true)
    if not units1 or not units1[1] or not units2 or not units2[1] then
        failed('no ACUs found')
        return
    end
    local acu1 = units1[1]
    local acu2 = units2[1]
    local pos1 = acu1:GetPosition()
    local pos2 = acu2:GetPosition()
    LOG('Threat test: ACU1 at (' .. string.format('%.0f,%.0f,%.0f', pos1[1], pos1[2], pos1[3]) .. ')')
    LOG('Threat test: ACU2 at (' .. string.format('%.0f,%.0f,%.0f', pos2[1], pos2[2], pos2[3]) .. ')')

    -- What the first army sees at the second commander
    local enemy_threat = brain1:GetThreatAtPosition(pos2, 16, false, 'Overall')
    LOG('Threat test: enemy threat at ACU2 pos = ' .. tostring(enemy_threat))
    if enemy_threat <= 0 then
        failed('GetThreatAtPosition returned 0 for enemy ACU')
        return
    end
    LOG('Threat test: GetThreatAtPosition OK')

    -- And at its own. It may be nought or not, by how near the enemy is.
    local own_threat = brain1:GetThreatAtPosition(pos1, 1, false, 'Overall')
    LOG('Threat test: enemy threat at ACU1 pos (radius 1) = ' .. tostring(own_threat))

    local hpos, hthreat = brain1:GetHighestThreatPosition(16, false, 'Overall')
    LOG('Threat test: highest threat pos = (' ..
        string.format('%.0f,%.0f,%.0f', hpos[1], hpos[2], hpos[3]) ..
        ') threat = ' .. tostring(hthreat))
    if hthreat <= 0 then
        failed('GetHighestThreatPosition returned 0')
        return
    end
    LOG('Threat test: GetHighestThreatPosition OK')

    local threats = brain1:GetThreatsAroundPosition(pos2, 16, false, 'Overall')
    LOG('Threat test: GetThreatsAroundPosition returned ' ..
        tostring(table.getn(threats)) .. ' cell(s)')
    if table.getn(threats) == 0 then
        failed('GetThreatsAroundPosition returned empty')
        return
    end
    for i, t in threats do
        LOG('  cell ' .. i .. ': (' ..
            string.format('%.0f, %.0f', t[1], t[2]) ..
            ') threat=' .. tostring(t[3]))
    end
    LOG('Threat test: GetThreatsAroundPosition OK')

    -- A platoon with the second commander in it
    local platoon = brain2:MakePlatoon('ThreatTestPlatoon', 'none')
    brain2:AssignUnitsToPlatoon(platoon, {acu2}, 'Attack', 'none')
    local pt = platoon:CalculatePlatoonThreat('Overall', ParseEntityCategory('ALLUNITS'))
    LOG('Threat test: CalculatePlatoonThreat = ' .. tostring(pt))
    if pt <= 0 then
        failed('CalculatePlatoonThreat returned 0')
        return
    end
    LOG('Threat test: CalculatePlatoonThreat OK')

    -- It has to find the first commander
    local closest = platoon:FindClosestUnit('Attack', 'Enemy', true,
        ParseEntityCategory('ALLUNITS'))
    if not closest then
        failed('FindClosestUnit returned nil')
        return
    end
    local cid = closest:GetEntityId()
    LOG('Threat test: FindClosestUnit found entity #' .. tostring(cid))
    LOG('Threat test: FindClosestUnit OK')

    -- An order has a number, by which one can ask whether it is still going on
    local cmd_id = platoon:MoveToLocation({pos2[1] + 20, pos2[2], pos2[3]})
    LOG('Threat test: MoveToLocation returned cmd_id=' .. tostring(cmd_id))
    if not cmd_id or cmd_id == 0 then
        failed('MoveToLocation did not return command ID')
        return
    end
    LOG('Threat test: command ID system OK')

    WaitTicks(1)
    local active = platoon:IsCommandsActive(cmd_id)
    LOG('Threat test: IsCommandsActive(cmd_id) = ' .. tostring(active))
    if not active then
        failed('IsCommandsActive false while unit should be moving')
        return
    end

    -- After a stop it is not
    platoon:Stop()
    WaitTicks(1)
    local still_active = platoon:IsCommandsActive(cmd_id)
    LOG('Threat test: IsCommandsActive after Stop = ' .. tostring(still_active))
    if still_active then
        failed('IsCommandsActive still true after Stop')
        return
    end
    LOG('Threat test: IsCommandsActive OK')

    platoon:SetPrioritizedTargetList('Attack', {categories.ALLUNITS})
    local pri = platoon:FindPrioritizedUnit('Attack', 'Enemy', true,
        pos2, 4096)
    if not pri then
        failed('FindPrioritizedUnit returned nil')
        return
    end
    LOG('Threat test: FindPrioritizedUnit found entity #' ..
        tostring(pri:GetEntityId()))
    LOG('Threat test: FindPrioritizedUnit OK')

    brain2:DisbandPlatoon(platoon)

    __osc_threat_checks = 11 -- all of them, for it has come this far
    LOG('THREAT TEST: ALL PASSED')
end)
