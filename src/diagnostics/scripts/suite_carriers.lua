-- Two carriers and an air transport. Returns the number of each and its StorageSlots: 0 if the
-- blueprint has none, -1 if there is no such blueprint.
local function slots(id)
    for _, bp in __blueprints do
        if type(bp) == 'table' and bp.BlueprintId and string.lower(bp.BlueprintId) == id then
            return bp.Transport and bp.Transport.StorageSlots or 0
        end
    end
    return -1
end

local function make(id, x, z)
    return CreateUnit(id, 1, x, GetSurfaceHeight(x, z), z):GetEntityId()
end

return make('ues0401', 96, 96), slots('ues0401'),
    make('urs0303', 384, 96), slots('urs0303'),
    make('uea0107', 672, 96), slots('uea0107')
