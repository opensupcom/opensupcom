-- A builder that has to walk decides so once, when its order starts. It goes to a place beside
-- the site and begins there, not at the first moment the site comes within reach. FAF's
-- engineer script waits until the builder is nearer than 12, then clears its orders and gives
-- them again.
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

local function clear(x0, z0, x1, z1)
    for _, prop in GetReclaimablesInRect(Rect(x0, z0, x1, z1)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local x, z = site(60)
    clear(x - 5, z - 5, x + 65, z + 65)
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    commander:SetProductionPerSecondEnergy(5000)
    commander:SetProductionPerSecondMass(500)
    commander:SetProductionActive(true)

    local function place(bp, px, pz)
        return CreateUnitHPR(bp, 'ARMY_1', px, GetSurfaceHeight(px, pz), pz, 0, 0, 0)
    end
    -- An engineer that counts how often it is told its building failed.
    local function engineer(px, pz)
        local unit = place('uel0105', px, pz)
        local told = unit.OnFailedToBuild
        unit.failures = 0
        unit.OnFailedToBuild = function(self)
            self.failures = self.failures + 1
            return told(self)
        end
        return unit
    end
    local function idle(unit) return table.getn(unit:GetCommandQueue()) == 0 end
    local function begun(unit, ticks)
        for tick = 1, ticks do
            if unit.UnitBeingBuilt then return tick end
            WaitTicks(1)
        end
    end
    -- Stop work and clear it away.
    local function leave(unit)
        local thing = unit.UnitBeingBuilt
        IssueClearCommands({ unit })
        WaitTicks(5)
        if thing and not thing:BeenDestroyed() then thing:Destroy() end
        WaitTicks(15)
    end
    -- How far a unit's middle is outside the ground a building claims.
    local function outside(unit, bp, px, pz)
        local physics, foot, at = __blueprints[bp].Physics, __blueprints[bp].Footprint, unit:GetPosition()
        local x0 = px - foot.SizeX / 2 + (physics.SkirtOffsetX or 0)
        local z0 = pz - foot.SizeZ / 2 + (physics.SkirtOffsetZ or 0)
        return math.max(x0 - at[1], at[1] - x0 - physics.SkirtSizeX, z0 - at[3], at[3] - z0 - physics.SkirtSizeZ)
    end
    local reach = __blueprints.uel0105.Economy.MaxBuildDistance or 5

    -- From across the field.
    local far = engineer(x + 50.5, z + 12.5)
    WaitTicks(3)
    IssueBuildMobile({ far }, { x + 12.5, 0, z + 12.5 }, 'ueb0101', {})
    begun(far, 600)
    local from = far:GetPosition()
    from = { from[1], from[2], from[3] }
    local left = outside(far, 'ueb0101', x + 12.5, z + 12.5)
    gate.row(far.UnitBeingBuilt and left > 1 and left <= 3 and left < reach,
        'it begins beside the site, ' .. left .. ' from it, not at its reach of ' .. reach)
    WaitTicks(10)
    local now = far:GetPosition()
    gate.row(VDist2(now[1], now[3], from[1], from[3]) < 0.1 and far:IsUnitState('Building'), 'and stands still there')
    leave(far)
    far:Destroy()

    -- With its own ground against the site it steps aside first.
    local close = engineer(x + 34.5, z + 12.5)
    WaitTicks(3)
    local before = outside(close, 'ueb0101', x + 30.5, z + 12.5)
    IssueBuildMobile({ close }, { x + 30.5, 0, z + 12.5 }, 'ueb0101', {})
    begun(close, 200)
    left = outside(close, 'ueb0101', x + 30.5, z + 12.5)
    gate.row(before < 1 and close.UnitBeingBuilt and left > 1, 'one ' .. before .. ' from the site begins from ' .. left)
    leave(close)

    -- In reach and clear of it, it does not move.
    now = close:GetPosition()
    from = { now[1], now[2], now[3] }
    -- Its arm turns there at once, and it begins when that points at the site.
    local told, sent, prepare = GetGameTick(), nil, close.OnPrepareArmToBuild
    close.OnPrepareArmToBuild = function(self)
        sent = sent or GetGameTick() - told
        return prepare(self)
    end
    IssueBuildMobile({ close }, { math.floor(from[1]) - 6.5, 0, math.floor(from[3]) + 0.5 }, 'ueb0101', {})
    local wait = begun(close, 100)
    now = close:GetPosition()
    gate.row(wait and sent and sent <= 3 and VDist2(now[1], now[3], from[1], from[3]) < 0.1, 'one that may work from where it is begins at once: its arm after '
        .. tostring(sent) .. ' ticks, and the building after ' .. tostring(wait))
    leave(close)
    close:Destroy()

    -- Taken back before it was begun, by a unit still rolling from something
    -- else, and taken back on the way.
    local fickle = engineer(x + 50.5, z + 20.5)
    WaitTicks(3)
    IssueMove({ fickle }, { x + 30, 0, z + 20 })
    WaitTicks(20)
    IssueClearCommands({ fickle })
    IssueBuildMobile({ fickle }, { x + 12, 0, z + 20 }, 'ueb1101', {})
    IssueClearCommands({ fickle })
    WaitTicks(5)
    gate.row(fickle.failures == 0, 'an order taken back in the tick it was given is no failure, told ' .. fickle.failures .. ' times')
    IssueBuildMobile({ fickle }, { x + 12, 0, z + 20 }, 'ueb1101', {})
    WaitTicks(5)
    IssueClearCommands({ fickle })
    WaitTicks(5)
    gate.row(fickle.failures == 1, 'one taken back on the way is, told ' .. fickle.failures .. ' times')
    fickle:Destroy()

    -- Somebody else builds on the site while it is on its way.
    local late = engineer(x + 50.5, z + 30.5)
    WaitTicks(3)
    IssueBuildMobile({ late }, { x + 12, 0, z + 30 }, 'ueb1101', {})
    WaitTicks(20)
    local taken = place('ueb1106', x + 12, z + 30)
    for _ = 1, 600 do
        if idle(late) then break end
        WaitTicks(1)
    end
    gate.row(idle(late) and not late.UnitBeingBuilt and late.failures == 1, 'a site taken meanwhile ends the order, told ' .. late.failures .. ' times')
    gate.row(table.getn(brain:GetUnitsAroundPoint(categories.STRUCTURE, { x + 12, 0, z + 30 }, 2, 'Ally')) == 1, 'and nothing is put on top')
    taken:Destroy()
    late:Destroy()

    -- Walled in: it cannot get there, and the order does not go on for ever.
    local prisoner = engineer(x + 45.5, z + 45.5)
    for d = -2, 2 do
        place('ueb5101', x + 45.5 + d, z + 43.5)
        place('ueb5101', x + 45.5 + d, z + 47.5)
        if d > -2 and d < 2 then
            place('ueb5101', x + 43.5, z + 45.5 + d)
            place('ueb5101', x + 47.5, z + 45.5 + d)
        end
    end
    WaitTicks(3)
    IssueBuildMobile({ prisoner }, { x + 12, 0, z + 45 }, 'ueb1101', {})
    local ticks
    for tick = 1, 1500 do
        if idle(prisoner) then ticks = tick break end
        WaitTicks(1)
    end
    gate.row(ticks and prisoner.failures == 1 and not prisoner.UnitBeingBuilt,
        'one that cannot get there gives up after ' .. tostring(ticks) .. ' ticks, told ' .. prisoner.failures .. ' times')
    prisoner:Destroy()

    -- FAF's own sequence, at a plant whose reach ends just where the script looks.
    local spot, nearest
    local home = { brain:GetArmyStartPos() }
    for _, marker in import('/lua/sim/scenarioutilities.lua').GetMarkers() do
        local p = marker.position
        if marker.type == 'Hydrocarbon' and p and brain:CanBuildStructureAt('ueb1102', p) then
            for _, side in { 1, -1 } do
                local flat = true
                for d = 0, 40, 2 do
                    flat = flat and math.abs(GetTerrainHeight(p[1] + side * d, p[3]) - p[2]) < 2
                        and GetSurfaceHeight(p[1] + side * d, p[3]) == GetTerrainHeight(p[1] + side * d, p[3])
                end
                local away = VDist2(p[1], p[3], home[1], home[2])
                if flat and (not nearest or away < nearest) then
                    spot, nearest = { at = p, side = side }, away
                end
            end
        end
    end
    clear(spot.at[1] - 45, spot.at[3] - 20, spot.at[1] + 45, spot.at[3] + 20)
    local repair = import('/lua/ai/aiutilities.lua').EngineerTryRepair or function(army, unit, what, where)
        for _, thing in army:GetUnitsAroundPoint(ParseEntityCategory(what), where, 1, 'Ally') or {} do
            IssueRepair({ unit }, thing)
        end
    end
    local desk = import('/lua/sim/EngineerManager.lua').EngineerManager
    for try = 1, 4 do
        local at = spot.at
        local worker = engineer(at[1] + spot.side * (24 + try * 1.3), at[3])
        WaitTicks(3)
        brain:BuildStructure(worker, 'ueb1102', { at[1], at[3], 0 }, false)
        for _ = 1, 100 do
            local p = worker:GetPosition()
            if VDist2Sq(p[1], p[3], at[1], at[3]) < 144 then break end
            WaitTicks(7)
        end
        IssueClearCommands({ worker })
        repair(brain, worker, 'ueb1102', at)
        brain:BuildStructure(worker, 'ueb1102', { at[1], at[3], 0 }, false)
        for _ = 1, 100 do
            if worker:IsUnitState('Building') or worker:IsUnitState('Repairing') then break end
            WaitTicks(1)
        end
        WaitTicks(5)
        gate.row(worker:IsUnitState('Building') and not worker:IsUnitState('Repairing'), 'try ' .. try .. ": after the script's second look it builds")
        local list = setmetatable({ ConsumptionUnits = { Engineers = { UnitsList = { worker } } } }, { __index = desk })
        local found = list:GetEngineersWantingAssistance(categories.HYDROCARBON, categories.ALLUNITS)
        if try == 4 then
            gate.row(found[1] == worker, 'and is found by those who look for somebody to help')
        end
        IssueClearCommands({ worker })
        WaitTicks(5)
        for _, thing in brain:GetUnitsAroundPoint(categories.STRUCTURE, at, 2, 'Ally') do thing:Destroy() end
        worker:Destroy()
        WaitTicks(10)
    end
    gate.done()
end)
