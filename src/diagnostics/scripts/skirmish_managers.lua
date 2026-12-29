-- Three questions about the managers: who holds the places of the builders for power, how many
-- engineers are outside their base's circle, and what GetHighestBuilder itself says.
local tools = __osc_skirmish

local function holder(platoon)
    if not platoon then
        return 'NOHANDLE'
    end
    -- Without it the platoon has been disbanded, and the place is lost.
    if not platoon._c_object then
        return 'DEAD-LEAKED'
    end
    local ok, units = pcall(platoon.GetPlatoonUnits, platoon)
    local count = ok and units and table.getn(units) or 0
    return count > 0 and 'live' .. count or 'live-EMPTY'
end

local function power_places(brain)
    local words = {}
    for _, found in ipairs(tools.managers(brain)) do
        for _, builder in ipairs(tools.builders(found.manager)) do
            if builder.InstanceCount and builder.BuilderName and string.find(builder.BuilderName, 'Power') then
                for number, place in pairs(builder.InstanceCount) do
                    if place.Status ~= 'Available' then
                        table.insert(words, found.base .. '/' .. builder.BuilderName .. '#' .. number
                            .. '=' .. holder(place.PlatoonHandle))
                    end
                end
            end
        end
    end
    return table.concat(words, ' ')
end

-- TaskFinished sends those outside on.
local function circles(brain)
    local words = {}
    for _, base in ipairs(tools.bases(brain)) do
        local manager = base.managers.EngineerManager
        if manager and manager.Location and manager.Radius then
            local inside, outside, far = 0, 0, 0
            local engineers = manager.ConsumptionUnits and manager.ConsumptionUnits.Engineers
            for _, unit in pairs(engineers and engineers.UnitsList or {}) do
                local ok, position = nil, nil
                if unit and not unit.Dead then
                    ok, position = pcall(unit.GetPosition, unit)
                end
                if ok and position then
                    local distance = VDist3(manager.Location, position)
                    if distance <= manager.Radius then
                        inside = inside + 1
                    else
                        outside = outside + 1
                        if distance > manager.Radius * 2 then
                            far = far + 1
                        end
                    end
                end
            end
            table.insert(words, string.format('%s@(%.0f,%.0f)r=%.0f in=%d out=%d far=%d', base.name,
                manager.Location[1], manager.Location[3], manager.Radius, inside, outside, far))
        end
    end
    return table.concat(words, ' ')
end

-- Only for a few, because GetHighestBuilder changes something.
local function ask_a_few(brain)
    local asked, yes, no = 0, 0, 0
    local pool = brain:GetPlatoonUniquelyNamed('ArmyPool')
    for _, unit in pairs(pool and pool:GetPlatoonUnits() or {}) do
        if asked < 3 and unit and not unit.Dead and EntityCategoryContains(categories.ENGINEER, unit) then
            local manager = unit.BuilderManagerData and unit.BuilderManagerData.EngineerManager
            if manager then
                asked = asked + 1
                local ok, builder = pcall(manager.GetHighestBuilder, manager, 'Any', {unit})
                if ok and builder then
                    yes = yes + 1
                else
                    no = no + 1
                end
            end
        end
    end
    return string.format('sampled=%d realSaysYES=%d realSaysNO=%d', asked, yes, no)
end

return function(army)
    local brain = ArmyBrains[army]
    return string.format('powerSlots[%s] | mgrGeom: %s | realGetHighestBuilder: %s',
        power_places(brain), circles(brain), ask_a_few(brain))
end
