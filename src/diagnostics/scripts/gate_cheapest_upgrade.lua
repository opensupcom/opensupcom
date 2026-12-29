-- The quickest upgrade of a unit that needs no other one, and its slot.
return function(blueprint)
    local best, slot, time
    for name, entry in __blueprints[blueprint].Enhancements do
        if type(entry) == 'table' and entry.Slot and entry.Icon and not entry.Prerequisite
           and not string.find(name, 'Remove')
           and (not time or entry.BuildTime < time or entry.BuildTime == time and name < best) then
            best, slot, time = name, entry.Slot, entry.BuildTime
        end
    end
    return best, slot
end
