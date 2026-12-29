-- For the log: the commander's DeathWeapon, and the armor of those around it.
local text = 'wep=' .. tostring(__osc_acu:GetWeaponCount())
local weapon = __osc_acu.WeaponInstances and __osc_acu.WeaponInstances['DeathWeapon']
text = text .. ' hasDW=' .. tostring(weapon ~= nil)
if weapon then text = text .. ' dwFire=' .. type(weapon.Fire) end
text = text .. ' beingBuilt=' .. tostring(__osc_acu:IsBeingBuilt())
for _, w in __osc_acu:GetBlueprint().Weapon do
    if w.Label == 'DeathWeapon' then
        local function ring(name)
            return tostring(w[name .. 'Damage']) .. '/' .. tostring(w[name .. 'Radius']) .. '/' ..
                tostring(w[name .. 'TotalTime'])
        end
        text = text .. ' fireOnDeath=' .. tostring(w.FireOnDeath) .. ' dmgType=' .. tostring(w.DamageType) ..
            ' inner=' .. ring('NukeInnerRing') .. ' outer=' .. ring('NukeOuterRing')
    end
end
local function armor(unit) return tostring(unit:GetBlueprint().Defense.ArmorType) end
return text .. ' structArmor=' .. armor(__osc_vic[1]) .. ' mobArmor=' .. armor(__osc_mob[1]) ..
    ' acuArmor=' .. armor(__osc_acu)
