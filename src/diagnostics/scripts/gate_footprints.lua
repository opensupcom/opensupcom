-- How many unit blueprints have no footprint of numbers, and the name of one.
local bad, example = 0, nil
for id, bp in __blueprints do
    if type(bp) == 'table' and bp.Physics and bp.Physics.MotionType then
        local foot = bp.Footprint
        if type(foot) ~= 'table' or type(foot.SizeX) ~= 'number' or type(foot.SizeZ) ~= 'number' then
            bad = bad + 1
            example = example or id
        end
    end
end
return bad, example
