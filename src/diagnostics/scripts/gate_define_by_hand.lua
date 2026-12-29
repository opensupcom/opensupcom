-- Reads category strings as retail does, over the blueprints: commas join, spaces intersect, names that no
-- blueprint has are passed over. Everything is in the global __osc_by_hand, for both Lua states.
local hand = {}
rawset(_G, '__osc_by_hand', hand)

local known = {ALLUNITS = true, ALLPROJECTILES = true}
for id, bp in __blueprints do
    if type(id) == 'string' and type(bp) == 'table' then
        known[id] = true
        for _, category in bp.Categories or {} do
            if type(category) == 'string' then known[category] = true end
        end
    end
end

-- All units by name, and the categories of each.
hand.units = EntityCategoryGetUnitList(categories.ALLUNITS)
table.sort(hand.units)
hand.has = {}
for _, id in hand.units do
    local set = {ALLUNITS = true}
    set[id] = true
    for _, category in __blueprints[id].Categories or {} do set[category] = true end
    hand.has[id] = set
end

-- What the engine lists for a category.
function hand.listed(category)
    local ids = EntityCategoryGetUnitList(category)
    table.sort(ids)
    return table.concat(ids, ' ')
end

-- What the string gives by our own reading.
function hand.read(text)
    local ids = {}
    for _, id in hand.units do
        for part in string.gfind(text, '[^,]+') do
            local named, all = false, true
            for word in string.gfind(part, '[^ ]+') do
                if known[word] then
                    named = true
                    if not hand.has[id][word] then all = false end
                end
            end
            if named and all then
                table.insert(ids, id)
                break
            end
        end
    end
    return table.concat(ids, ' ')
end

-- Whether the string has a name that no blueprint has.
function hand.is_odd(text)
    for word in string.gfind(text, '[^ ,]+') do
        if not known[word] then return true end
    end
    return false
end

-- Calls `body` with every category string of a unit's blueprint.
function hand.each_text(bp, body)
    local function visit(value)
        if type(value) == 'string' then
            body(value)
        elseif type(value) == 'table' then
            for _, entry in value do visit(entry) end
        end
    end
    visit(bp.Economy and bp.Economy.BuildableCategory)
    for _, w in bp.Weapon or {} do
        if type(w) == 'table' then
            visit(w.TargetPriorities)
            visit(w.TargetRestrictOnlyAllow)
            visit(w.TargetRestrictDisallow)
        end
    end
end
