-- An entry of a unit's Weapon table with DummyWeapon = true is a note to the scripts and the
-- interface. Retail's engine makes no weapon of it (exe 0x006aca46): GetWeapon(i) counts the
-- others.
gate.want = 4
gate.ticks = 1500

ForkThread(function()
    WaitTicks(1)
    local sx, sz = ArmyBrains[1]:GetArmyStartPos()
    local x, z = sx + 30, sz + 30
    local function make(id, army)
        return CreateUnitHPR(id, army or 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end

    -- Every unit with such an entry has the others, in the blueprint's order.
    local units, dummies, wrong, both = 0, 0, {}, {}
    for id, bp in __blueprints do
        if string.len(id) == 7 and bp.Physics and bp.Weapon and bp.Categories then
            local real = {}
            for _, w in bp.Weapon do
                if w.DummyWeapon then
                    dummies = dummies + 1
                    if w.FireOnDeath then table.insert(both, id) end
                else
                    table.insert(real, w)
                end
            end
            if table.getn(real) < table.getn(bp.Weapon) then
                units = units + 1
                local unit = make(id)
                local good = unit:GetWeaponCount() == table.getn(real)
                for i, w in real do
                    good = good and unit:GetWeapon(i):GetBlueprint().Label == w.Label
                end
                if not good then table.insert(wrong, id .. ' has ' .. unit:GetWeaponCount() .. ' of ' .. table.getn(real)) end
                unit:Destroy()
                WaitTicks(1)
            end
        end
    end
    gate.row(units > 0 and table.getn(wrong) == 0, units .. ' units with ' .. dummies .. ' dummies; wrong: '
        .. table.getn(wrong) .. ' ' .. table.concat(wrong, ', ', 1, math.min(3, table.getn(wrong))))
    gate.row(table.getn(both) == 0, 'and no dummy is one the scripts fire on death ' .. table.concat(both, ', '))

    -- The shipped tables have them last. In a mod's they may be first.
    local bp = __blueprints.ual0401
    local first, second = bp.Weapon[1].Label, bp.Weapon[2].Label
    bp.Weapon[1].DummyWeapon = true
    local unit = make('ual0401')
    gate.row(unit:GetWeapon(1):GetBlueprint().Label == second, 'with ' .. first .. ' a dummy the first weapon is ' .. unit:GetWeapon(1):GetBlueprint().Label)
    unit:Destroy()
    bp.Weapon[1].DummyWeapon = nil
    WaitTicks(1)
    unit = make('ual0401')
    gate.row(unit:GetWeapon(1):GetBlueprint().Label == first, 'and without, ' .. unit:GetWeapon(1):GetBlueprint().Label)
    unit:Destroy()
    gate.done()
end)
