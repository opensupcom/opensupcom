-- The TurretYawSpeed that a blueprint states for the weapon with that label, or -1.
return function(blueprint, label)
    local bp = __blueprints[blueprint]
    if not bp or not bp.Weapon then return -1 end
    for _, w in bp.Weapon do
        if w.Label == label then return w.TurretYawSpeed or -1 end
    end
    return -1
end
