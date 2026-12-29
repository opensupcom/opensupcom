-- How wide the skirt of a building is on its longer side, and whether a row of it can be dragged out.
return function(blueprint)
    local bp = __blueprints[blueprint]
    return math.max(bp.Physics.SkirtSizeX, bp.Physics.SkirtSizeZ), table.find(bp.Categories, 'DRAGBUILD') ~= nil
end
