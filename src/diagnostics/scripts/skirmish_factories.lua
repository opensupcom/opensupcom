-- Factories: how many build and how many are idle, and how many no longer have what would wake them
-- up. For four idle ones what the AI would find for them; if there is something, nobody has asked.
local tools = __osc_skirmish

local function choices(brain, factory)
    local data = factory.BuilderManagerData
    local manager = data and data.FactoryBuildManager
    local builders = manager and data.BuilderType and manager.BuilderData
        and manager.BuilderData[data.BuilderType]
    local open, low, unfit, refused = 0, 0, 0, 0
    local best, reasons = 'NONE', {}
    for _, builder in pairs(builders and builders.Builders or {}) do
        if builder.Priority < 1 then
            low = low + 1
        elseif not manager:BuilderParamCheck(builder, {factory}) then
            unfit = unfit + 1
        else
            local reason = tools.first_refusal(brain, builder)
            if reason then
                refused = refused + 1
                tools.count(reasons, reason)
            else
                open = open + 1
                if best == 'NONE' then
                    best = tools.label(builder)
                end
            end
        end
    end
    local why = tools.top(reasons, 2)
    return string.format('pick=%s ok=%d priLow=%d param=%d cond=%d:%s', best, open, low, unfit, refused,
        why ~= '' and ' ' .. why or '')
end

-- FactoryUnit:RolloffBody waits until the product is further away than its size. FAF leaves
-- UnitBeingBuilt set, so it only counts while the factory is busy.
local function product_on_pad(factory)
    local product = factory.UnitBeingBuilt
    if not product then
        return 'none'
    end
    local blueprint = product:GetBlueprint()
    local size = 0.5 * (blueprint.SizeX or 0)
    if size < (blueprint.SizeZ or 0) then
        size = 0.5 * blueprint.SizeZ
    end
    size = size * size
    local here, there = factory:GetPosition(), product:GetPosition()
    local dx, dz = here[1] - there[1], here[3] - there[3]
    local distance = dx * dx + dz * dz
    local state = 'ON-PAD(stale)'
    if distance > size then
        state = 'CLEAR'
    elseif factory:IsUnitState('Busy') or factory:IsUnitState('BlockCommandQueue') then
        state = 'ON-PAD(stuck)'
    end
    return string.format('%s dead=%s d=%.2f size=%.2f %s', blueprint.BlueprintId or '?',
        tostring(product.Dead or false), distance, size, state)
end

local function describe(brain, factory, callbacks)
    local data, blueprint = factory.BuilderManagerData, factory:GetBlueprint()
    local points = blueprint.Physics and blueprint.Physics.RollOffPoints
    return string.format('[%s mgr=%s bType=%s cb=%d ubb=%s %s rollOffPts=%s waitingOn=%s]',
        blueprint.BlueprintId or '?', data and 'y' or 'NO', data and tostring(data.BuilderType) or '-',
        callbacks, factory.UnitBeingBuilt and 'y' or 'n', choices(brain, factory),
        points and tostring(table.getn(points)) or 'MISSING', product_on_pad(factory))
end

return function(army)
    local brain = ArmyBrains[army]
    local all, building, idle, no_manager, no_callback, with_product = 0, 0, 0, 0, 0, 0
    local examples = {}
    for _, factory in ipairs(brain:GetListOfUnits(categories.FACTORY * categories.STRUCTURE, false) or {}) do
        if not factory.Dead and factory:GetFractionComplete() == 1 then
            all = all + 1
            local on_built = factory.EventCallbacks and factory.EventCallbacks.OnUnitBuilt
            local callbacks = on_built and table.getn(on_built) or 0
            if callbacks == 0 then no_callback = no_callback + 1 end
            if factory.UnitBeingBuilt then with_product = with_product + 1 end
            if not factory.BuilderManagerData then no_manager = no_manager + 1 end
            if factory:IsUnitState('Building') then
                building = building + 1
            else
                idle = idle + 1
                if table.getn(examples) < 4 then
                    table.insert(examples, describe(brain, factory, callbacks))
                end
            end
        end
    end
    return string.format('factories=%d building=%d IDLE=%d | noMgrData=%d noOnUnitBuiltCb=%d'
        .. ' staleUnitBeingBuilt=%d | %s',
        all, building, idle, no_manager, no_callback, with_product, table.concat(examples, ' '))
end
