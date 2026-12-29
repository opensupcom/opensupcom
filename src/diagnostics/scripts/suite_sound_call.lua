-- Calls PlayUnitSound or one of its like on the unit of suite_sound_unit.lua.
return function(method, sound)
    return __osc_usound_unit[method](__osc_usound_unit, sound)
end
