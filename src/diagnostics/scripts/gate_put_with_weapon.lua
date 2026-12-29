-- Makes a unit and keeps it in the global of the test. The weapon with that label is mostly a DummyWeapon,
-- of which the engine makes none; it is a real one while this unit is made.
return function(blueprint, label, x, z)
    local entry
    for _, w in __blueprints[blueprint].Weapon do
        if w.Label == label then entry = w end
    end
    local dummy = entry.DummyWeapon
    entry.DummyWeapon = nil
    __osc_tc = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    entry.DummyWeapon = dummy
    return __osc_tc ~= nil
end
