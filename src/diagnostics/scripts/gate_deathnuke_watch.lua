-- Notes every hit on the buildings by itself, by its type, and their health before.
__osc_dntype = 'Deathnuke'
for _, w in __osc_acu:GetBlueprint().Weapon do
    if w.Label == 'DeathWeapon' and w.DamageType then __osc_dntype = tostring(w.DamageType) end
end
__osc_hp0, __osc_dn = {}, {}
for i, building in __osc_vic do
    local hits = {log = {}, nuke = 0, all = 0}
    local OnDamage = building.OnDamage
    __osc_dn[i] = hits
    __osc_hp0[i] = building:GetHealth()
    building.OnDamage = function(self, instigator, amount, vector, kind)
        table.insert(hits.log, tostring(kind) .. ':' .. string.format('%.1f', amount))
        hits.all = hits.all + amount
        if tostring(kind) == __osc_dntype then hits.nuke = hits.nuke + amount end
        return OnDamage(self, instigator, amount, vector, kind)
    end
end
