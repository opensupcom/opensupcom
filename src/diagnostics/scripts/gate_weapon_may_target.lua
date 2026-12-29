-- Whether another unit is of the category that a weapon's blueprint has in that field: true, false, or '' if
-- it has none.
return function(id, label, field, other)
    for _, w in GetEntityById(id):GetBlueprint().Weapon do
        if w.Label == label then
            local category = w[field]
            if not category then return '' end
            return EntityCategoryContains(ParseEntityCategory(category), GetEntityById(other))
        end
    end
    return 'no such weapon'
end
