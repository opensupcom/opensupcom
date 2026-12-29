-- The same for a blueprint that FAF has made from another one by adding upgrades. It has no script of its own,
-- so the class comes from the script beside its Source. The weapons are checked as well.
return function(blueprint)
    if not __osc_tc then return 'no unit' end
    local bp = __blueprints[blueprint]
    if not (bp and bp.Source) then return 'no Source' end
    local base = string.gsub(bp.Source, '_[^_/]*$', '')
    local module = import(base .. '_script.lua')
    if type(module) ~= 'table' then return 'import failed: ' .. base end
    local class = rawget(module, 'TypeClass')
    if type(class) ~= 'table' then return 'module has no TypeClass' end
    if getmetatable(__osc_tc) ~= class then return 'unit metatable ~= base script TypeClass' end

    local labels = {}
    if class.Weapons then
        for label in class.Weapons do table.insert(labels, label) end
    end
    table.sort(labels)
    for _, label in labels do
        local weapon = __osc_tc:GetWeaponByLabel(label)
        local wanted = rawget(class.Weapons, label)
        if weapon and wanted then
            -- A weapon that is in a state has the state as its metatable, and that one's is the class.
            local meta = getmetatable(weapon)
            if meta ~= wanted and getmetatable(meta) ~= wanted then
                return 'weapon wrapper not under its script class: ' .. label
            end
        end
    end
    return 'ok'
end
