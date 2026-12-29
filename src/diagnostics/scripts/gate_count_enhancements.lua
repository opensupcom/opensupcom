-- How many slots for enhancements a unit's blueprint has, and how many enhancements for them.
return function(blueprint)
    local bp = __blueprints[blueprint]
    if not bp or not bp.Enhancements then return 0, 0 end
    local slots, enhancements = 0, 0
    for _ in bp.Enhancements.Slots or {} do slots = slots + 1 end
    for name, entry in bp.Enhancements do
        if name ~= 'Slots' and type(entry) == 'table' and entry.Slot then
            enhancements = enhancements + 1
        end
    end
    return slots, enhancements
end
