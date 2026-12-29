-- NotifyUpgrade(from, to), which every building calls when what it became is done, hands over
-- its orders, its place in its platoon, its share of health and those who guard it (exe
-- 0x006d38f0). What is made at its maker's own place has its maker's fire state (0x00601412).
gate.want = 9
gate.ticks = 8000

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
    local x, z = site(48)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 53, z + 53)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    commander:SetProductionPerSecondEnergy(50000)
    commander:SetProductionPerSecondMass(5000)
    commander:SetProductionActive(true)

    local function make(id, dx, dz)
        return CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function finish(unit)
        for _ = 1, 50 do
            if unit.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local next = unit.UnitBeingBuilt
        for _ = 1, 3000 do
            if not next or next:GetFractionComplete() == 1 then break end
            WaitTicks(1)
        end
        WaitTicks(2)
        return next
    end

    -- A damaged radar that nobody mends. FAF's script counts the damage and not the share: it
    -- sets the health of the old one just before, so that is when to look.
    local share
    local shipped = NotifyUpgrade
    rawset(_G, 'NotifyUpgrade', function(from, to)
        share = share or from:GetHealth() / from:GetMaxHealth()
        return shipped(from, to)
    end)
    local radar = make('ueb3101', 40, 40)
    WaitTicks(3)
    radar:SetRegenRate(0)
    radar:SetHealth(radar, radar:GetMaxHealth() * 0.5)
    IssueUpgrade({ radar }, 'ueb3201')
    local next = finish(radar)
    gate.row(next and radar:BeenDestroyed() and share < 0.95 and math.abs(next:GetHealth() / next:GetMaxHealth() - share) < 0.05,
        'at ' .. share .. ' of its health it becomes one at ' .. next:GetHealth() / next:GetMaxHealth())

    -- A factory in a platoon, with an engineer who guards it and work behind.
    local hall, helper = make('ueb0101', 14, 14), make('uel0105', 26, 14)
    WaitTicks(3)
    hall:SetBuildRate(200)
    hall:SetFireState('HoldFire')
    local platoon = brain:MakePlatoon('', '')
    brain:AssignUnitsToPlatoon(platoon, { hall }, 'Support', 'None')
    IssueGuard({ helper }, hall)
    SetAlliance(1, 2, 'Ally') SetAlliance(2, 1, 'Ally')
    local friend = CreateUnitHPR('uel0105', 'ARMY_2', x + 26, GetSurfaceHeight(x + 26, z + 20), z + 20, 0, 0, 0)
    WaitTicks(2)
    IssueGuard({ friend }, hall)
    IssueUpgrade({ hall }, 'ueb0201')
    IssueBuildFactory({ hall }, 'uel0101', 1)
    WaitTicks(5)
    gate.row(helper:GetGuardedUnit() == hall and hall:GetFireState() == 1, 'an engineer helps a factory that holds its fire')
    local bigger = finish(hall)
    gate.row(bigger and hall:BeenDestroyed() and bigger:GetFireState() == 1, 'the bigger one holds its fire too')
    local squad = brain:PlatoonExists(platoon) and platoon:GetSquadUnits('Support') or {}
    gate.row(table.getn(squad) == 1 and squad[1] == bigger, 'it is in the platoon and in the squad of the old one')
    gate.row(not helper:IsDead() and helper:GetGuardedUnit() == bigger and table.getn(helper:GetCommandQueue()) == 1,
        'the engineer guards it, by the order it had')
    gate.row(not friend:IsDead() and friend:GetGuardedUnit() == bigger, 'so does an engineer of an ally')
    local guards = bigger:GetGuards()
    gate.row(table.getn(guards) == 2 and (guards[1] == helper or guards[2] == helper), 'and it knows of both')
    for _ = 1, 100 do
        if bigger.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local product = bigger.UnitBeingBuilt
    gate.row(product and product:GetUnitId() == 'uel0101', 'it begins what was ordered behind the upgrade')
    gate.row(product and product:GetFireState() == 1, 'and its product holds its fire')
    gate.done()
end)
