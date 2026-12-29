-- What the overcharge weapon of the commander has and does, asked step by step as its script does it:
-- "key=value key=value ...", each value one word.
return function(label)
    local unit = __osc_a
    if not unit then return 'no unit' end
    local weapon = unit:GetWeaponByLabel(label)
    if not weapon then return 'GetWeaponByLabel returned nil' end
    local out = {}
    local function say(key, value)
        table.insert(out, key .. '=' .. string.gsub(tostring(value), ' ', '_'))
    end

    -- The class that the unit's script names, and not the base class that it falls back on.
    local class = unit:GetWeaponClass(label)
    local own = unit.Weapons and unit.Weapons[label]
    say('ownClass', own ~= nil and class == own)

    -- A weapon that is in a state has that state as its metatable, so each member of the class is looked
    -- for on the weapon itself.
    local declared, reachable, missing = 0, 0, ''
    for key in type(class) == 'table' and class or {} do
        if type(key) == 'string' and string.sub(key, 1, 2) ~= '__' then
            declared = declared + 1
            if weapon[key] ~= nil then
                reachable = reachable + 1
            else
                missing = missing .. key .. ','
            end
        end
    end
    say('declared', declared)
    say('reachable', reachable)
    say('missing', missing == '' and '-' or missing)

    -- What this game has. With rawget, because reading an unknown name raises an error.
    local loaded, weapons = pcall(import, '/lua/sim/defaultweapons.lua')
    say('corpusOC', loaded and rawget(weapons, 'OverchargeWeapon') ~= nil)
    say('ocClass', weapon.CanOvercharge ~= nil)

    unit:SetOverchargePaused(true)
    say('pausedT', unit:IsOverchargePaused())
    unit:SetOverchargePaused(false)
    say('pausedF', unit:IsOverchargePaused())
    say('aimManip', unit:GetWeaponManipulatorByLabel(label) ~= nil)

    -- Switched on and off by the scripts, and the `enabled` that FAF keeps.
    local ran, why = pcall(weapon.OnEnableWeapon, weapon)
    say('onEnable', ran or 'ERR:' .. tostring(why))
    say('enabledOn', weapon.enabled)
    ran, why = pcall(weapon.OnDisableWeapon, weapon)
    say('onDisable', ran or 'ERR:' .. tostring(why))
    say('enabledOff', weapon.enabled)

    -- Only with an OverchargeWeapon; nil or an error is right without one.
    say('energyRequired', weapon.EnergyRequired)
    ran, why = pcall(weapon.CanOvercharge, weapon)
    say('canOC', ran and tostring(why) or 'ERR:' .. tostring(why))
    return table.concat(out, ' ')
end
