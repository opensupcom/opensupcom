-- Whether the weapon with that label, which the unit's script does not name, works as a plain Weapon.
return function(label)
    if not __osc_tc then return 'no unit' end
    local weapon = __osc_tc:GetWeaponByLabel(label)
    if not weapon then return 'no wrapper for undeclared label' end
    local class = __osc_tc:GetWeaponClass(label)
    if type(class) ~= 'table' then return 'GetWeaponClass returned no class' end
    -- The class is its metatable, or one state below.
    local meta = getmetatable(weapon)
    if meta ~= class and getmetatable(meta) ~= class then
        return 'undeclared weapon not under the base Weapon class'
    end
    if type(weapon.CanFire) ~= 'function' then return 'no CanFire' end
    if type(weapon:CanFire()) ~= 'boolean' then return 'CanFire did not answer' end
    return 'ok'
end
