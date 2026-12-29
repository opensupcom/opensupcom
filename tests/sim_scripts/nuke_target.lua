-- A nuke goes to the place it is ordered to, whatever else its launcher is shooting at.
-- FAF asks the launcher for its target when the missile is made (OnTrackTargetGround), and
-- Unit:GetTargetEntity is what the unit was ORDERED to attack (exe 0x006cb640), never what
-- one of its weapons found by itself. Every launcher of a nuke that has other weapons.
gate.ticks = 3000

local launchers = {}
for id, bp in __blueprints do
    local nuke, others = false, 0
    for _, w in bp.Weapon or {} do
        if w.NukeWeapon and w.CountedProjectile then nuke = w
        elseif not w.ManualFire and not w.DummyWeapon and not w.CountedProjectile and (w.Damage or 0) > 0
            and (w.MinRadius or 0) < 12 and (w.MaxRadius or 0) > 20 then others = others + 1 end
    end
    local motion = bp.Physics and bp.Physics.MotionType
    if type(id) == 'string' and nuke and others > 0 and (motion == 'RULEUMT_Water' or motion == 'RULEUMT_SurfacingSub')
        and bp.BlueprintId == id then
        table.insert(launchers, { id = id, nuke = nuke })
    end
end
table.sort(launchers, function(a, b) return a.id < b.id end)
gate.want = 1 + 3 * table.getn(launchers)

ForkThread(function()
    WaitTicks(1)
    gate.row(table.getn(launchers) > 0, table.getn(launchers) .. ' ships have a nuke and other weapons')
    -- Deep water, each well away from the others.
    local free = {}
    for z = 100, 900, 100 do
        for x = 100, 600, 100 do
            local deep = true
            for dz = -30, 30, 10 do
                for dx = -30, 30, 10 do
                    if GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) < 6 then deep = false end
                end
            end
            if deep then table.insert(free, { x, z }) end
        end
    end
    local left = table.getn(launchers)
    for n, it in launchers do
        local id, at = it.id, free[n]
        ForkThread(function()
            local ship = CreateUnitHPR(id, 'ARMY_1', at[1], GetSurfaceHeight(at[1], at[2]), at[2], 0, 0, 0)
            ship:SetMaxHealth(4000000) ship:SetHealth(ship, 4000000)
            ship:GiveNukeSiloAmmo(1)
            -- Enemies that do not shoot: a ship, a submarine and an aircraft, one of which
            -- any of its weapons can reach.
            local enemies = {}
            for k, enemy in { 'uea0101', 'ues0203', 'ues0103' } do
                local e = CreateUnitHPR(enemy, 'ARMY_2', at[1] + 14, GetSurfaceHeight(at[1], at[2]), at[2] - 16 + 8 * k, 0, 0, 0)
                e:SetMaxHealth(4000000) e:SetHealth(e, 4000000)
                for i = 1, e:GetWeaponCount() do e:SetWeaponEnabledByLabel(e:GetWeapon(i):GetBlueprint().Label, false) end
                enemies[e:GetEntityId()] = true
            end
            local function fights()
                for i = 1, ship:GetWeaponCount() do
                    local t = ship:GetWeapon(i):GetCurrentTarget()
                    if t and enemies[t:GetEntityId()] then return true end
                end
                return false
            end
            local waited = 0
            while waited < 300 and not fights() do WaitTicks(1) waited = waited + 1 end
            local found = fights()
            gate.row(found and ship:GetTargetEntity() == nil,
                id .. (found and ' shoots at what it found, and nobody ordered that' or ' found nothing to shoot at'))

            local missile
            for i = 1, ship:GetWeaponCount() do
                local w = ship:GetWeapon(i)
                if w:GetBlueprint().NukeWeapon then
                    local make = w.CreateProjectileForWeapon
                    w.CreateProjectileForWeapon = function(self, bone) missile = make(self, bone) return missile end
                end
            end
            local to = { at[1] + 200, GetSurfaceHeight(at[1] + 200, at[2]), at[2] }
            IssueNuke({ ship }, to)
            waited = 0
            while waited < 400 and not missile do WaitTicks(1) waited = waited + 1 end
            local off = -1
            if missile then
                WaitTicks(2)
                local t = missile:GetCurrentTargetPosition()
                off = VDist2(t[1], t[3], to[1], to[3])
                missile:Destroy()
            end
            gate.row(missile and off < 5, id .. (missile and '\'s nuke flies to ' .. math.floor(off + 0.5) .. ' ogrids from the place it was ordered to' or ' launched nothing'))

            -- What it is ordered to attack, on the other hand, is its target.
            IssueClearCommands({ ship })
            local enemy
            for i = 1, ship:GetWeaponCount() do
                local t = ship:GetWeapon(i):GetCurrentTarget()
                if t and enemies[t:GetEntityId()] then enemy = t end
            end
            if enemy then IssueAttack({ ship }, enemy) end
            waited = 0
            while waited < 200 and ship:GetTargetEntity() ~= enemy do WaitTicks(1) waited = waited + 1 end
            gate.row(enemy and ship:GetTargetEntity() == enemy, id .. ' is ordered to attack one of them, and that is its target')
            left = left - 1
        end)
    end
    while left > 0 do WaitTicks(1) end
    gate.done()
end)
