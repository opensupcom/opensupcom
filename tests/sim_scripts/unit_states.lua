-- What a script hears of a unit that is under way. Moving is the state of a move task and of
-- nothing else (exe 0x0061ec9f and 0x0061fdb1 are all that set it): of an order to move, and of
-- the walk of an engineer to its work. A patrol and an attack-move are one task (0x006219eb)
-- with the state Patrolling. FAF's fighter-bombers ask for the first.
gate.want = 9
gate.ticks = 3000

ForkThread(function()
    WaitTicks(1)
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    local brain = ArmyBrains[1]
    -- Level dry ground, 100 by 24.
    local x, z
    for tz = 40, 940, 8 do
        for tx = 40, 870, 8 do
            local good = not x
            for dz = 0, 24, 4 do
                for dx = 0, 100, 4 do
                    local ground = GetTerrainHeight(tx + dx, tz + dz)
                    good = good and GetSurfaceHeight(tx + dx, tz + dz) == ground
                        and math.abs(ground - GetTerrainHeight(tx, tz)) < 1.5
                end
            end
            if good then x, z = tx, tz end
        end
    end
    local rock
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        local bp = IsProp(prop) and EntityCategoryContains(categories.RECLAIMABLE, prop) and prop:GetBlueprint()
        if bp and bp.Economy and (bp.Economy.ReclaimMassMax or 0) > 0 then rock = rock or bp.BlueprintId end
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 30, z - 30, x + 130, z + 54)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(30)
    local function at(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function make(bp, dx, dz)
        local p = at(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function says(unit)
        return (unit:IsUnitState('Moving') and 'Moving ' or '') .. (unit:IsUnitState('Patrolling') and 'Patrolling' or '')
    end

    for i, bp in { 'uel0201', 'uea0103' } do
        for _, case in { { 'a move', IssueMove, 'Moving ' }, { 'an attack-move', IssueAggressiveMove, 'Patrolling' },
                         { 'a patrol', IssuePatrol, 'Patrolling' } } do
            local unit = make(bp, 4.5, 12.5)
            WaitTicks(5)
            case[2]({ unit }, at(90.5, 12.5))
            WaitTicks(30)
            gate.row(says(unit) == case[3], bp .. ' on ' .. case[1] .. ' is ' .. says(unit))
            unit:Destroy()
            WaitTicks(2)
        end
    end

    -- The state ends with the order, and the next order begins in the next tick (exe 0x007514d0).
    local tank = make('uel0201', 4.5, 12.5)
    WaitTicks(5)
    IssueMove({ tank }, at(90.5, 12.5))
    WaitTicks(30)
    local before = says(tank)
    IssueClearCommands({ tank })
    IssueMove({ tank }, at(90.5, 20.5))
    gate.row(before == 'Moving ' and says(tank) == '', 'its order is replaced: it was ' .. before .. 'and is ' .. says(tank))
    WaitTicks(1)
    gate.row(says(tank) == 'Moving ', 'in the next tick it is ' .. says(tank))
    tank:Destroy()
    WaitTicks(2)

    -- An engineer on an attack-move walks to a stone beside its way: that is a move.
    brain:TakeResource('Mass', brain:GetEconomyStored('MASS'))
    brain:TakeResource('Energy', brain:GetEconomyStored('ENERGY'))
    local engineer = make('uel0105', 4.5, 12.5)
    local p = at(20, 20)
    CreatePropHPR(rock, p[1], p[2], p[3], 0, 0, 0)
    WaitTicks(5)
    IssueAggressiveMove({ engineer }, at(90.5, 12.5))
    WaitTicks(20)
    gate.row(says(engineer) == 'Moving Patrolling', 'an engineer that walks to its work is ' .. says(engineer))
    gate.done()
end)
