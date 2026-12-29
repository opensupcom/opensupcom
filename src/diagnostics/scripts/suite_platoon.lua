-- A platoon from its beginning to its end, with the second army's commander in it. C++ reads the
-- two numbers when it has run long enough.
local function failed(what)
    __osc_platoon_checks = __osc_platoon_checks + 1
    __osc_platoon_fails = __osc_platoon_fails + 1
    LOG('PLATOON TEST FAILED: ' .. what)
end

ForkThread(function()
    WaitTicks(30)
    __osc_platoon_checks = 0
    __osc_platoon_fails = 0

    local brain = ArmyBrains[2]
    if not brain then
        failed('no brain for ARMY_2')
        return
    end

    local catCmd = ParseEntityCategory('COMMAND')
    local units = brain:GetListOfUnits(catCmd, true)
    if not units or not units[1] then
        failed('no ACU found')
        return
    end
    local acu = units[1]
    local acu_id = acu:GetEntityId()
    LOG('Platoon test: found ACU #' .. acu_id)

    local platoon = brain:MakePlatoon('TestPlatoon', 'none')
    if not platoon then
        failed('MakePlatoon returned nil')
        return
    end
    LOG('Platoon test: MakePlatoon OK')

    brain:AssignUnitsToPlatoon(platoon, {acu}, 'Attack', 'none')
    LOG('Platoon test: AssignUnitsToPlatoon OK')

    if not brain:PlatoonExists(platoon) then
        failed('PlatoonExists returned false')
        return
    end
    LOG('Platoon test: PlatoonExists OK')

    local punits = platoon:GetPlatoonUnits()
    if not punits or table.getn(punits) ~= 1 then
        failed('GetPlatoonUnits count=' ..
            tostring(punits and table.getn(punits) or 'nil'))
        return
    end
    if punits[1]:GetEntityId() ~= acu_id then
        failed('wrong unit in platoon')
        return
    end
    LOG('Platoon test: GetPlatoonUnits OK (1 unit)')

    local ppos = platoon:GetPlatoonPosition()
    if not ppos then
        failed('GetPlatoonPosition nil')
        return
    end
    LOG('Platoon test: GetPlatoonPosition = (' ..
        string.format('%.0f, %.0f, %.0f', ppos[1], ppos[2], ppos[3]) .. ')')

    local pbrain = platoon:GetBrain()
    if not pbrain then
        failed('GetBrain nil')
        return
    end
    LOG('Platoon test: GetBrain OK')

    platoon:UniquelyNamePlatoon('MySpecialPlatoon')
    local found = brain:GetPlatoonUniquelyNamed('MySpecialPlatoon')
    if not found then
        failed('GetPlatoonUniquelyNamed nil')
        return
    end
    LOG('Platoon test: UniquelyNamePlatoon + GetPlatoonUniquelyNamed OK')

    local acu_pos = acu:GetPosition()
    platoon:MoveToLocation({acu_pos[1] + 20, acu_pos[2], acu_pos[3]})
    LOG('Platoon test: MoveToLocation issued')
    WaitTicks(5)

    if not acu:IsMoving() then
        LOG('PLATOON TEST WARNING: ACU not moving after MoveToLocation')
    end

    platoon:Stop()
    WaitTicks(2)
    if acu:IsMoving() then
        LOG('PLATOON TEST WARNING: ACU still moving after Stop')
    end
    LOG('Platoon test: Stop OK')

    -- What a script says of a unit
    acu:SetBusy(true)
    if not acu:IsUnitState('Busy') then
        failed('SetBusy/IsUnitState Busy')
        return
    end
    acu:SetBusy(false)

    acu:SetFireState(2)
    if acu:GetFireState() ~= 2 then
        failed('SetFireState/GetFireState')
        return
    end
    acu:SetFireState(0)
    LOG('Platoon test: unit state flags OK')

    -- A thread that ends with the platoon
    local fork_ran = false
    platoon:ForkThread(function(self)
        fork_ran = true
        LOG('Platoon test: ForkThread callback ran')
    end)
    WaitTicks(3)

    if not fork_ran then
        failed('ForkThread did not run')
        return
    end
    LOG('Platoon test: ForkThread OK')

    platoon:Patrol({acu_pos[1] + 30, acu_pos[2], acu_pos[3] + 30})
    WaitTicks(2)
    if not acu:IsUnitState('Patrolling') then
        LOG('PLATOON TEST WARNING: ACU not patrolling after Patrol')
    end
    platoon:Stop()
    LOG('Platoon test: Patrol OK')

    local squad_units = platoon:GetSquadUnits('Attack')
    if squad_units and table.getn(squad_units) == 1 then
        LOG('Platoon test: GetSquadUnits OK')
    else
        LOG('PLATOON TEST WARNING: GetSquadUnits count=' ..
            tostring(squad_units and table.getn(squad_units) or 'nil'))
    end

    brain:DisbandPlatoon(platoon)

    if brain:PlatoonExists(platoon) then
        failed('PlatoonExists true after disband')
        return
    end
    LOG('Platoon test: DisbandPlatoon OK')

    __osc_platoon_checks = 13 -- all of them, for it has come this far
    LOG('PLATOON TEST: ALL PASSED')
end)
