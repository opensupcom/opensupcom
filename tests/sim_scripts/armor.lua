-- Damage is multiplied by what armordefinition.lua gives the target's armour for that kind of
-- damage, and by one for a kind it does not name. The unit's script is told the result and does
-- what it likes with it: CanTakeDamage is a field that it reads.
gate.want = 5
gate.ticks = 600

ForkThread(function()
    WaitTicks(1)
    local x, z = ArmyBrains[1]:GetArmyStartPos()
    local function place(bp, army, dx)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + 30), z + 30, 0, 0, 0)
    end
    local listed, kinds = {}, { NoSuchDamage = true }
    for _, armor in armordefinition do
        listed[armor[1]] = {}
        for i = 2, table.getn(armor) do
            local _, _, kind, mult = string.find(armor[i], '^(%S+)%s+(%S+)')
            listed[armor[1]][kind] = tonumber(mult)
            kinds[kind] = true
        end
    end
    -- One shipped unit for each armour that has something to tell apart.
    local units, names = {}, {}
    for id, bp in __blueprints do
        local armor = bp.Defense and bp.Defense.ArmorType
        if armor and listed[armor] and string.len(id) == 7 and string.sub(id, 1, 2) == 'ue'
            and (bp.Defense.MaxHealth or 0) > 200 and (bp.Defense.Shield.ShieldMaxHealth or 0) == 0
            and not (units[armor] and units[armor] < id) then
            units[armor] = id
        end
    end
    local shooter = place('uel0201', 'ARMY_2', -40)
    local wrong, asked, tests, reduced, dx = {}, {}, 0, 0, 0
    for armor, id in units do
        dx = dx + 12
        local unit = place(id, 'ARMY_1', dx)
        table.insert(names, id .. ' ' .. armor)
        WaitTicks(1)
        -- What the script is told. FAF's script has an Overcharge of its own.
        local told
        unit.OnDamage = function(self, instigator, amount) told = amount end
        for kind in kinds do
            local mult = listed[armor][kind] or 1
            told = 0
            Damage(shooter, shooter:GetPosition(), unit, 100, kind)
            tests = tests + 1
            if mult ~= 1 then reduced = reduced + 1 end
            if math.abs(told - 100 * mult) > 0.1 then
                table.insert(wrong, armor .. ' ' .. kind .. ' ' .. told .. ' not ' .. 100 * mult)
            end
            if math.abs(unit:GetArmorMult(kind) - mult) > 0.001 then
                table.insert(asked, armor .. ' ' .. kind .. ' ' .. unit:GetArmorMult(kind))
            end
        end
    end
    gate.row(reduced >= 2 and table.getn(names) >= 3,
        tests .. ' pairs, ' .. reduced .. ' with a multiplier of their own: ' .. table.concat(names, ', '))
    gate.row(table.getn(wrong) == 0, 'each is hit with 100 times its multiplier ' .. table.concat(wrong, ', '))
    gate.row(table.getn(asked) == 0, 'GetArmorMult says the same ' .. table.concat(asked, ', '))

    -- The field, as shield.lua and ScenarioFramework.lua write it.
    local tank = place('uel0201', 'ARMY_1', 0)
    WaitTicks(1)
    tank:SetRegenRate(0)
    local full = tank:GetHealth()
    tank.CanTakeDamage = false
    Damage(shooter, shooter:GetPosition(), tank, 50, 'Normal')
    gate.row(tank:GetHealth() == full, 'CanTakeDamage = false: nothing is lost')
    tank.CanTakeDamage = true
    Damage(shooter, shooter:GetPosition(), tank, 50, 'Normal')
    gate.row(tank:GetHealth() < full, 'and true again: ' .. full - tank:GetHealth())
    gate.done()
end)
