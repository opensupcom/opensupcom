-- Only what is RECLAIMABLE can be reclaimed (exe 0x00625df9), and no commander is: not by an
-- order, not by an engineer that looks for work on a patrol or an attack-move (0x00622861), and
-- not by whoever guards it.
gate.want = 11
gate.ticks = 9000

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
    local brain = ArmyBrains[1]
    local x, z = site(80)
    for _, prop in GetReclaimablesInRect(Rect(x - 40, z - 40, x + 120, z + 120)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        local unit = CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        for i = 1, unit:GetWeaponCount() do unit:GetWeapon(i):SetEnabled(false) end
        return unit
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function wait(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
        return test() and ticks
    end
    -- What a tank leaves when it falls, worth two seconds. (Commanders leave nothing.)
    local function wreck(dx, dz)
        local fallen = place('uel0201', 'ARMY_2', dx, dz)
        WaitTicks(2)
        fallen:CreateWreckageProp(0)
        fallen:Destroy()
        WaitTicks(2)
        for _, prop in GetReclaimablesInRect(Rect(x + dx - 3, z + dz - 3, x + dx + 3, z + dz + 3)) or {} do
            if IsProp(prop) then
                prop.GetReclaimCosts = function() return 2, 0, 10 end
                return prop
            end
        end
        error('no wreck')
    end
    -- Who it began to reclaim, by blueprint, or 'wreck'. A unit takes it eight seconds, so
    -- that there is time to help.
    local function listen(unit)
        local heard, shipped, costs = {}, unit.OnStartReclaim, unit.GetReclaimCosts
        unit.GetReclaimCosts = function(self, target)
            if IsUnit(target) then return 8, 0, 0 end
            return costs(self, target)
        end
        unit.OnStartReclaim = function(self, target)
            heard[IsProp(target) and 'wreck' or target:GetUnitId()] = true
            return shipped(self, target)
        end
        return heard
    end

    local without = {}
    for _, id in EntityCategoryGetUnitList(categories.ALLUNITS - categories.RECLAIMABLE) do table.insert(without, id) end
    table.sort(without)
    local all = table.getn(EntityCategoryGetUnitList(categories.ALLUNITS))
    gate.row(table.getsize(without) > 0 and table.getsize(without) < all / 4, 'not reclaimable are ' .. table.getsize(without)
        .. ' of ' .. all .. ' units: ' .. table.concat(without, ' '))
    local spared = true
    for _, id in EntityCategoryGetUnitList(categories.COMMAND) do
        if EntityCategoryContains(categories.RECLAIMABLE, id) then spared = false end
    end
    gate.row(spared, 'every commander among them')

    for name, issue in { ['an attack-move'] = IssueAggressiveMove, ['a patrol'] = IssuePatrol } do
        local commander, tank = place('uel0001', 'ARMY_2', 15, 45), place('uel0201', 'ARMY_2', 30, 45)
        local rest = wreck(42, 45)
        local engineer, helper = place('uel0105', 'ARMY_1', 5, 40), place('uel0105', 'ARMY_1', 2, 40)
        WaitTicks(3)
        local own, helped = listen(engineer), listen(helper)
        local whole, touched = commander:GetHealth(), false
        IssueGuard({ helper }, engineer)
        issue({ engineer }, spot(60, 40))
        local function done()
            for _, name in { 'MASS', 'ENERGY' } do brain:TakeResource(name, brain:GetEconomyStored(name)) end
            touched = touched or commander:GetHealth() < whole or commander:IsUnitState('BeingReclaimed')
            return tank:BeenDestroyed() and rest:BeenDestroyed()
        end
        local ticks = wait(1500, done)
        gate.row(ticks and own.uel0201 and own.wreck, 'an engineer on ' .. name .. ' reclaims an enemy tank, and a wreck: '
            .. tostring(ticks))
        gate.row(not touched and not own.uel0001, 'but not the commander, which has ' .. commander:GetHealth() .. ' of ' .. whole)
        gate.row(helped.uel0201 and not helped.uel0001, 'nor does the engineer that guards it, and helps with the tank')
        for _, unit in { engineer, helper, commander } do unit:Destroy() end
        for _, prop in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 90, z + 90)) or {} do
            if IsProp(prop) then prop:Destroy() end
        end
        WaitTicks(5)
    end

    -- By order: not the enemy's commander, not one's own, but one's own old extractor.
    local engineer = place('uel0105', 'ARMY_1', 5, 40)
    local theirs, ours = place('uel0001', 'ARMY_2', 9, 44), place('uel0001', 'ARMY_1', 9, 36)
    local extractor = place('ueb1103', 'ARMY_1', 20, 40)
    WaitTicks(3)
    for _, commander in { theirs, ours } do IssueReclaim({ engineer }, commander) end
    WaitTicks(60)
    gate.row(theirs:GetHealth() == theirs:GetMaxHealth() and ours:GetHealth() == ours:GetMaxHealth() and not engineer:IsUnitState('Reclaiming'),
        'an order to reclaim a commander is refused, one\'s own as well')
    IssueReclaim({ engineer }, extractor)
    gate.row(wait(1500, function() return extractor:BeenDestroyed() end), 'one\'s own extractor goes')
    local begun = place('uel0105', 'ARMY_1', 30, 60)
    IssueBuildMobile({ begun }, spot(36, 60), 'ueb1101', {})
    wait(200, function() return begun.UnitBeingBuilt and begun.UnitBeingBuilt:GetFractionComplete() > 0.1 end)
    local building = begun.UnitBeingBuilt
    begun:Destroy()
    WaitTicks(3)
    IssueReclaim({ engineer }, building)
    gate.row(building and wait(1500, function() return building:BeenDestroyed() end), 'and a building that nobody finishes')
    gate.done()
end)
