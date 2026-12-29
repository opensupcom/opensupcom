-- The walk to something that is there already. Repair, reclaim, capture and helping another
-- builder decide it once, as building does: to a place beside the target, and the work begins
-- when the walk is over. What is out of reach by then ends the order; a guard looks for work
-- again.
gate.want = 14
gate.ticks = 6000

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
    local x, z = site(60)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 65, z + 65)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    commander:SetProductionPerSecondEnergy(5000)
    commander:SetProductionPerSecondMass(500)
    commander:SetProductionActive(true)

    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function idle(unit) return table.getn(unit:GetCommandQueue()) == 0 end
    -- The tick it goes to work, if it does.
    local function begun(unit, state, ticks)
        for tick = 1, ticks do
            if unit:IsUnitState(state) then return tick end
            WaitTicks(1)
        end
    end
    -- How far a unit's middle is outside the ground of a factory at (px, pz).
    local fac = __blueprints.ueb0101
    local function outside(unit, px, pz, footprint)
        local at, w, h = unit:GetPosition(), fac.Physics.SkirtSizeX, fac.Physics.SkirtSizeZ
        local x0 = math.floor(px - fac.Footprint.SizeX / 2 + 0.5) + fac.Physics.SkirtOffsetX
        local z0 = math.floor(pz - fac.Footprint.SizeZ / 2 + 0.5) + fac.Physics.SkirtOffsetZ
        return math.max(x0 - at[1], at[1] - x0 - w, z0 - at[3], at[3] - z0 - h)
    end
    local function spot(unit)
        local p = unit:GetPosition()
        return { p[1], p[2], p[3] }
    end
    local function moved(unit, from) return VDist2(unit:GetPosition()[1], unit:GetPosition()[3], from[1], from[3]) end
    local reach = __blueprints.uel0105.Economy.MaxBuildDistance or 5

    -- Repair.
    local hall = place('ueb0101', 'ARMY_1', 12.5, 12.5)
    hall:SetHealth(nil, hall:GetMaxHealth() * 0.2)
    local fixer = place('uel0105', 'ARMY_1', 48.5, 12.5)
    WaitTicks(3)
    IssueRepair({ fixer }, hall)
    local at = begun(fixer, 'Repairing', 400)
    local left = outside(fixer, x + 12.5, z + 12.5)
    gate.row(at and left > 1 and left <= 3, 'a repair begins ' .. left .. ' from the building, not at the reach of ' .. reach)
    IssueClearCommands({ fixer })
    WaitTicks(20)
    local from = spot(fixer)
    IssueRepair({ fixer }, hall)
    at = begun(fixer, 'Repairing', 50)
    gate.row(at and at <= 3 and moved(fixer, from) < 0.1, 'in reach it repairs from where it is')
    fixer:Destroy()

    -- What it was sent to is somewhere else by the time it arrives.
    local tank = place('uel0201', 'ARMY_1', 15.5, 40.5)
    tank:SetHealth(nil, tank:GetMaxHealth() * 0.2)
    local chaser = place('uel0105', 'ARMY_1', 50.5, 40.5)
    WaitTicks(3)
    IssueRepair({ chaser }, tank)
    WaitTicks(20)
    Warp(tank, { x + 15.5, GetSurfaceHeight(x + 15.5, z + 58.5), z + 58.5 })
    local worked
    for _ = 1, 400 do
        worked = worked or chaser:IsUnitState('Repairing')
        if idle(chaser) then break end
        WaitTicks(1)
    end
    gate.row(idle(chaser) and not worked and math.abs(spot(chaser)[3] - z - 40.5) < 4, 'it does not run after what has gone, and the order ends')
    chaser:Destroy()
    tank:Destroy()

    -- Reclaim.
    local bp
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            bp = prop:GetBlueprint().BlueprintId
            break
        end
    end
    local function rock(dx, dz)
        local thing = CreatePropHPR(bp, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        thing.MaxMassReclaim, thing.MaxEnergyReclaim, thing.TimeReclaim = 4000, 0, 10 -- FAF's names
        thing.MassReclaim, thing.EnergyReclaim, thing.ReclaimTimeMassMult = 4000, 0, 10 -- and vanilla's
        return thing
    end
    local foot = __blueprints[bp].Footprint or {}
    local function cells(name)
        local n = foot[name] or 0
        return n > 0 and n or math.ceil(__blueprints[bp][name] or 1)
    end
    local half = math.max(cells('SizeX'), cells('SizeZ')) / 2
    local stone = rock(12.5, 50.5)
    local digger = place('uel0105', 'ARMY_1', 40.5, 50.5)
    WaitTicks(3)
    IssueReclaim({ digger }, stone)
    at = begun(digger, 'Reclaiming', 400)
    left = moved(digger, { x + 12.5, 0, z + 50.5 })
    gate.row(at and left <= half + 2.5 and left < half + reach, 'a reclaim begins ' .. left .. ' from the rock')
    IssueClearCommands({ digger })
    WaitTicks(20)
    from = spot(digger)
    IssueReclaim({ digger }, stone)
    at = begun(digger, 'Reclaiming', 50)
    gate.row(at and at <= 3 and moved(digger, from) < 0.1, 'in reach it reclaims from where it is')
    IssueClearCommands({ digger })
    WaitTicks(3)
    stone:Destroy()
    from = spot(digger)
    local under = rock(from[1] - x, from[3] - z)
    WaitTicks(3)
    IssueReclaim({ digger }, under)
    at = begun(digger, 'Reclaiming', 100)
    left = moved(digger, from)
    gate.row(at and left >= 1, 'on top of it, it steps ' .. left .. ' aside first')
    IssueClearCommands({ digger })
    WaitTicks(3)
    under:Destroy()
    digger:Destroy()

    -- Capture.
    local prize = place('ueb0101', 'ARMY_2', 30.5, 30.5)
    prize:SetCanTakeDamage(false)
    local thief = place('uel0105', 'ARMY_1', 58.5, 30.5)
    WaitTicks(3)
    IssueCapture({ thief }, prize)
    at = begun(thief, 'Capturing', 400)
    left = outside(thief, x + 30.5, z + 30.5)
    gate.row(at and left > 0 and left <= 2, 'a capture begins ' .. left .. ' from the building')
    IssueClearCommands({ thief })
    WaitTicks(20)
    from = spot(thief)
    IssueCapture({ thief }, prize)
    at = begun(thief, 'Capturing', 50)
    gate.row(at and at <= 3 and moved(thief, from) < 0.1, 'in reach it captures from where it is')
    IssueClearCommands({ thief })
    WaitTicks(5)
    prize:Destroy()
    thief:Destroy()

    -- Helping a builder.
    local mason = place('uel0105', 'ARMY_1', 24.5, 40.5)
    local mate = place('uel0105', 'ARMY_1', 55.5, 40.5)
    WaitTicks(3)
    IssueBuildMobile({ mason }, { x + 15.5, 0, z + 40.5 }, 'ueb0101', {})
    begun(mason, 'Building', 200)
    WaitTicks(5)
    IssueGuard({ mate }, mason)
    at = begun(mate, 'Building', 400)
    left = outside(mate, x + 15.5, z + 40.5)
    gate.row(at and left > 1 and left <= 3, 'a helper begins ' .. left .. ' from the site')
    from = spot(mate)
    WaitTicks(20)
    gate.row(moved(mate, from) < 0.1 and mate:IsUnitState('Building'), 'and stays there')
    local thing = mason.UnitBeingBuilt
    IssueClearCommands({ mason, mate })
    WaitTicks(5)
    if thing and not thing:BeenDestroyed() then thing:Destroy() end
    mason:Destroy()
    mate:Destroy()
    WaitTicks(5)

    -- Walled in, none of them gets there.
    local function wall(dx, dz)
        for d = -2, 2 do
            place('ueb5101', 'ARMY_1', dx + d, dz - 2)
            place('ueb5101', 'ARMY_1', dx + d, dz + 2)
            if d > -2 and d < 2 then
                place('ueb5101', 'ARMY_1', dx - 2, dz + d)
                place('ueb5101', 'ARMY_1', dx + 2, dz + d)
            end
        end
        return place('uel0105', 'ARMY_1', dx, dz)
    end
    hall:SetHealth(nil, hall:GetMaxHealth() * 0.2)
    local rest = rock(12.5, 30.5)
    local caught = { wall(40.5, 10.5), wall(40.5, 20.5), wall(40.5, 30.5) }
    WaitTicks(3)
    IssueRepair({ caught[1] }, hall)
    IssueReclaim({ caught[2] }, rest)
    IssueGuard({ caught[3] }, hall)
    -- It tries a dozen routes first, and slides along its wall in between.
    for _ = 1, 1500 do
        if idle(caught[1]) and idle(caught[2]) then break end
        WaitTicks(1)
    end
    gate.row(idle(caught[1]) and hall:GetHealth() < hall:GetMaxHealth(), 'a repair that cannot get there ends')
    gate.row(idle(caught[2]) and not rest:BeenDestroyed(), 'a reclaim that cannot get there ends')
    gate.row(not idle(caught[3]) and not caught[3]:IsUnitState('Repairing'), 'a guard stays on guard')
    gate.row(hall:GetHealth() < hall:GetMaxHealth() * 0.3, 'nothing was mended from afar')
    gate.done()
end)
