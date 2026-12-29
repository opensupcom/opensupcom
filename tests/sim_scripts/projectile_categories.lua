-- ALLPROJECTILES is every projectile, ALLUNITS every unit, and a prop is in neither (exe
-- 0x0052f790, 0x0052f620, 0x0052f760). FAF's Projectile.lua asks for ANTIMISSILE *
-- ALLPROJECTILES to let a cruise missile outlive a shot at it.
gate.want = 4
gate.ticks = 2000

local function in_all(thing)
    return (EntityCategoryContains(categories.ALLUNITS, thing) and 'unit' or '')
        .. (EntityCategoryContains(categories.ALLPROJECTILES, thing) and 'projectile' or '')
end

ForkThread(function()
    WaitTicks(1)
    for _, army in ListArmies() do
        if army ~= 'ARMY_1' then SetAlliance('ARMY_1', army, 'Ally') end
    end
    local x, z = 500, 500
    local y = GetSurfaceHeight(x, z)
    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x, y, z, 0, 0, 0)

    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and string.find(id, '^/projectiles/.*_proj%.bp$') then table.insert(ids, id) end
    end
    table.sort(ids)
    local right, by_id, interceptors = 0, 0, {}
    for _, id in ids do
        local shot = gate.send(tank, id, tank, 0, 40, 0, 0, 1, 0)
        local said = in_all(shot)
        if said == 'projectile' and EntityCategoryContains(categories.ALLPROJECTILES - categories.ANTIMISSILE, shot)
            == not EntityCategoryContains(categories.ANTIMISSILE, shot) then right = right + 1 end
        if in_all(id) == 'projectile' then by_id = by_id + 1 end
        if EntityCategoryContains(categories.ANTIMISSILE * categories.ALLPROJECTILES, shot) then
            table.insert(interceptors, id)
        end
        shot:Destroy()
    end
    local n = table.getn(ids)
    gate.row(n > 100 and right == n and by_id == n, right .. ' of ' .. n
        .. ' projectiles are in ALLPROJECTILES and not in ALLUNITS, ' .. by_id .. ' by their id')
    gate.row(in_all(tank) == 'unit' and in_all('uel0201') == 'unit', 'a tank is in ALLUNITS alone, by its id too')
    local prop = CreateProp({ x, y, z }, '/env/evergreen/props/trees/pine06_s1_prop.bp')
    gate.row(prop and in_all(prop) == '', 'a tree is in neither')

    -- What the shipped script does with it: a cruise missile that an anti-missile
    -- shot runs into goes on, and one that hits a unit does not.
    local missile = gate.send(tank, '/projectiles/TIFMissileCruise01/TIFMissileCruise01_proj.bp', tank, 0, 40, 0, 0, 1, 0)
    local shot = gate.send(tank, interceptors[1], tank, 0, 60, 0, 0, 1, 0)
    if missile.OnImpactDestroy then
        missile:OnImpactDestroy('Projectile', shot)
        local survived = not missile:BeenDestroyed()
        missile:OnImpactDestroy('Unit', tank)
        WaitTicks(2)
        gate.row(survived and IsDestroyed(missile), 'a cruise missile survives ' .. interceptors[1] .. ' and not a tank')
    else
        gate.row(table.getn(interceptors) > 0, table.getn(interceptors) .. ' anti-missile shots; this Projectile.lua does not ask')
    end
    gate.done()
end)
