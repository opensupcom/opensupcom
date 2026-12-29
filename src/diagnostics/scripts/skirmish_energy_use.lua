-- What uses an army's energy, by kind of unit, and whether what the engine takes agrees with
-- what the scripts say (ActiveConsumption).
local tools = __osc_skirmish

-- What the unit takes a second, or nil if that is nothing.
local function draws(unit)
    local ok, energy = pcall(unit.GetConsumptionPerSecondEnergy, unit)
    return ok and energy and energy > 0.01 and energy or nil
end

local function blueprint(unit)
    return tostring(unit:GetBlueprint().BlueprintId)
end

-- Every unit counts once, for the first kind it belongs to, so the sum has to be the brain's.
local function by_kind(brain)
    local kinds = {
        {'ENGINEER', categories.ENGINEER},
        {'FACTORY', categories.FACTORY},
        {'MASSEXTRACTION', categories.MASSEXTRACTION},
        {'MASSFABRICATION', categories.MASSFABRICATION},
        {'SHIELD', categories.SHIELD},
        {'RADAR/INTEL', categories.RADAR + categories.SONAR + categories.OMNI},
        {'DEFENSE', categories.DEFENSE},
        {'MOBILE', categories.MOBILE},
        {'STRUCTURE', categories.STRUCTURE},
    }
    local total, active, inactive, unbuilt = 0, 0, 0, 0
    local counted, lines = {}, {}
    for _, kind in ipairs(kinds) do
        local sum, units = 0, 0
        for _, unit in pairs(brain:GetListOfUnits(kind[2], false)) do
            local ok, id = pcall(unit.GetEntityId, unit)
            if ok and not counted[id] and not unit.Dead then
                counted[id] = true
                units = units + 1
                local asked, energy = pcall(unit.GetConsumptionPerSecondEnergy, unit)
                if asked and energy then
                    sum = sum + energy
                end
                -- The brain leaves out those that are switched off or being built.
                if draws(unit) then
                    if unit.ActiveConsumption then
                        active = active + energy
                    else
                        inactive = inactive + energy
                    end
                    local known, being_built = pcall(unit.IsBeingBuilt, unit)
                    if known and being_built then
                        unbuilt = unbuilt + energy
                    end
                end
            end
        end
        if sum > 0.01 then
            total = total + sum
            table.insert(lines, {sum, string.format('%s=%.0f(n=%d,%.2f/u)', kind[1], sum, units,
                units > 0 and sum / units or 0)})
        end
    end
    table.sort(lines, function(a, b) return a[1] > b[1] end)
    local words = {}
    for i = 1, math.min(6, table.getn(lines)) do
        table.insert(words, lines[i][2])
    end
    return total, table.concat(words, ' '),
        string.format('SPLIT active=%.0f inactive=%.0f ofWhichUnbuilt=%.0f', active, inactive, unbuilt)
end

-- An engineer in the pool must use none.
local function engineers(brain)
    local pooled = {}
    local pool = brain:GetPlatoonUniquelyNamed('ArmyPool')
    for _, unit in pairs(pool and pool:GetPlatoonUnits() or {}) do
        local ok, id = pcall(unit.GetEntityId, unit)
        if ok then
            pooled[id] = true
        end
    end
    local drawing, of_pool, most = 0, 0, 0
    for _, unit in pairs(brain:GetListOfUnits(categories.ENGINEER, false)) do
        local energy = not unit.Dead and draws(unit)
        if energy then
            drawing = drawing + 1
            most = math.max(most, energy)
            local ok, id = pcall(unit.GetEntityId, unit)
            if ok and pooled[id] then
                of_pool = of_pool + 1
            end
        end
    end
    return string.format('engineersDrawing=%d (ofWhichPOOLED=%d) max=%.1f/u', drawing, of_pool, most)
end

-- The first engineer that uses energy and builds nothing.
local function idle_engineer(brain)
    for _, unit in pairs(brain:GetListOfUnits(categories.ENGINEER, false)) do
        local energy = not unit.Dead and not unit.UnitBeingBuilt and draws(unit)
        if energy then
            return string.format('ActiveConsumption=%s rate %.1f', tostring(unit.ActiveConsumption), energy)
        end
    end
    return 'no-sample'
end

local function builders(brain)
    local live, live_off, stale = 0, 0, 0
    local stalled, left_over = {}, {}
    for _, unit in pairs(brain:GetListOfUnits(categories.CONSTRUCTION, false)) do
        local target = not unit.Dead and unit.UnitBeingBuilt
        if target then
            local ok, done = pcall(target.GetFractionComplete, target)
            if not target.Dead and ok and done and done < 1.0 then
                live = live + 1
                if not unit.ActiveConsumption then
                    live_off = live_off + 1
                    tools.count(stalled, blueprint(unit))
                end
            else
                stale = stale + 1
                tools.count(left_over, blueprint(unit))
            end
        end
    end
    -- Those that help, by GetFocusUnit, the engine's own answer; UnitBeingAssist only says that
    -- they were told to.
    local helping, helping_off, off = 0, 0, {}
    for _, unit in pairs(brain:GetListOfUnits(categories.CONSTRUCTION, false)) do
        if not unit.Dead then
            local ok, focus = pcall(unit.GetFocusUnit, unit)
            if ok and focus and not unit.UnitBeingBuilt then
                helping = helping + 1
                if not unit.ActiveConsumption then
                    helping_off = helping_off + 1
                    tools.count(off, blueprint(unit))
                end
            end
        end
    end
    return string.format('liveTargets=%d STALLED(live+ActiveConsumption=false)=%d [%s] staleUBB=%d [%s]'
        .. ' | ASSISTERS=%d ofWhichOFF=%d [%s]',
        live, live_off, tools.top(stalled, 4), stale, tools.top(left_over, 4),
        helping, helping_off, tools.top(off, 4))
end

return function(army)
    local brain = ArmyBrains[army]
    local total, kinds, split = by_kind(brain)
    return string.format('drawSum=%.0f | %s | %s | OWNERSHIP idle: %s | building: %s | %s',
        total, kinds, engineers(brain), idle_engineer(brain), builders(brain), split)
end
