-- What a commander's explosion has to do to a building, by the blueprints and the `armordefinition` of this
-- game: the factor of its armor and the damage. Less than 0 when something is missing: -1 the DeathWeapon,
-- -2 the table, -3 the armor, -4 the type of damage.
local function armor_factor(armor, damage)
    if not armordefinition then return -2 end
    for _, entry in armordefinition do
        if entry[1] == armor then
            for i = 2, table.getn(entry) do
                local space = string.find(entry[i], ' ')
                if space and string.sub(entry[i], 1, space - 1) == damage then
                    return tonumber(string.sub(entry[i], space + 1))
                end
            end
            return -4
        end
    end
    return -3
end

local damage, rings
for _, w in __osc_acu:GetBlueprint().Weapon do
    if w.Label == 'DeathWeapon' then
        damage = w.DamageType
        rings = (w.NukeInnerRingDamage or 0) + (w.NukeOuterRingDamage or 0)
    end
end
if not damage then return -1, -1 end
local factor = armor_factor(__osc_vic[1]:GetBlueprint().Defense.ArmorType, damage)
if rings <= 0 then return factor, -1 end
return factor, factor < 0 and factor or rings * factor
