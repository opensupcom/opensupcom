-- FAF's blueprints have CategoriesHash, vanilla's do not, so it is made from Categories where it is
-- missing. Returns for how many.
local made = 0
for id, blueprint in pairs(__blueprints) do
    if type(blueprint) == 'table' and blueprint.Categories and not blueprint.CategoriesHash then
        local hash = {}
        for _, category in pairs(blueprint.Categories) do
            if type(category) == 'string' then
                hash[category] = true
            end
        end
        blueprint.CategoriesHash = hash
        made = made + 1
    end
    -- The engine makes a category of every unit's id (exe 0x0052f4d0). FAF's scripts put it in as well,
    -- but not into the blueprints they make of others: a carried factory (uel0401ef) had the name of the
    -- one it is a copy of, and its panel no button back to its ship.
    if type(blueprint) == 'table' and type(id) == 'string' and blueprint.CategoriesHash then
        blueprint.CategoriesHash[id] = true
    end
end
return made
