-- How many aircraft there are, how many of them have a wreck, and how many may leave it in the
-- air. Six of those with a wreck are kept in __aw_spawn. By the motion type, not by names.
local aircraft, with_wreck, in_air = 0, 0, 0
local ids = {}
for _, bp in __blueprints do
    if type(bp) == 'table' and bp.Physics and bp.Physics.MotionType == 'RULEUMT_Air' then
        aircraft = aircraft + 1
        if bp.Wreckage and bp.Wreckage.Blueprint then
            with_wreck = with_wreck + 1
            if bp.Wreckage.WreckageLayers and bp.Wreckage.WreckageLayers.Air then
                in_air = in_air + 1
            end
            table.insert(ids, bp.BlueprintId)
        end
    end
end
table.sort(ids)

local spawn = {}
for i = 1, math.min(6, table.getn(ids)) do
    table.insert(spawn, ids[math.mod(i * 37, table.getn(ids)) + 1])
end
rawset(_G, '__aw_spawn', spawn)
return aircraft, with_wreck, in_air
