-- A weapon with SlavedToBody has its unit turn to it. The surface motion controller does it
-- whenever the unit stands (exe 0x006c893d): it begins when the target is SlavedToBodyArcRange
-- off the bow and stops within half of that, or keeps it AttackAngle off. Every surface unit of
-- the game with such a weapon, one after another: created with its back to a target in range,
-- with no orders and only that weapon on.
gate.want = 7
gate.ticks = 12000

-- A square of dry land or of deep water.
local function site(size, wet)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good, first = true, GetTerrainHeight(x, z)
            for dz = 0, size, 8 do
                for dx = 0, size, 8 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if wet then good = surface - ground > 6 else good = surface == ground and math.abs(ground - first) < 1.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

local function degrees(unit, target)
    local p, q, h = unit:GetPosition(), target:GetPosition(), unit:GetHeading()
    local d = math.mod((math.atan2(q[1] - p[1], q[3] - p[3]) - h) * 180 / math.pi + 900, 360) - 180
    return math.abs(d)
end

ForkThread(function()
    WaitTicks(1)
    local lx, lz = site(64)
    local wx, wz = site(64, true)
    for _, thing in GetReclaimablesInRect(Rect(lx - 10, lz - 10, lx + 74, lz + 74)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    gate.watch(lx + 32, lz + 32, 80)
    gate.watch(wx + 32, wz + 32, 80)
    local list = {}
    for id, bp in __blueprints do
        if string.len(id) == 7 and bp.Physics and bp.Weapon and bp.Physics.MotionType
            and bp.Physics.MotionType ~= 'RULEUMT_Air' and bp.Physics.MotionType ~= 'RULEUMT_None' then
            for i, w in bp.Weapon do
                -- (Not the storm that a dying Ythotha leaves: it lives by a script.)
                if w.SlavedToBody and not w.DummyWeapon and w.TargetPriorities and not w.ManualFire and id ~= 'xsl0402' then
                    table.insert(list, { id = id, w = w, i = i, bp = bp })
                end
            end
        end
    end
    table.sort(list, function(a, b) if a.id == b.id then return a.i < b.i end return a.id < b.id end)

    local silent, askew, worst = {}, {}, 0
    for _, case in list do
        local bp, w = case.bp, case.w
        local motion = bp.Physics.MotionType
        local naval = motion == 'RULEUMT_Water' or motion == 'RULEUMT_SurfacingSub'
            or (w.FireTargetLayerCapsTable and not w.FireTargetLayerCapsTable.Land)
        local x, z = lx + 32, lz + 4
        if naval then x, z = wx + 32, wz + 4 end
        local unit = CreateUnitHPR(case.id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, math.pi, 0)
        unit:SetCanTakeDamage(false)
        unit:SetFireState(0)
        -- Vanilla's Seraphim destroyer dives when it is made: up again for its guns.
        local caps = w.FireTargetLayerCapsTable or {}
        WaitTicks(2)
        if unit:GetCurrentLayer() == 'Sub' or table.getn(unit:GetCommandQueue()) > 0 then
            if not caps.Sub then
                for _ = 1, 300 do
                    if unit:GetCurrentLayer() == 'Sub' then break end
                    WaitTicks(1)
                end
                IssueDive({ unit })
                for _ = 1, 300 do
                    if unit:GetCurrentLayer() == 'Water' then break end
                    WaitTicks(1)
                end
            end
        end
        local gun
        for i = 1, unit:GetWeaponCount() do
            local other = unit:GetWeapon(i)
            if other:GetBlueprint().Label == w.Label then gun = other else other:SetEnabled(false) end
        end
        -- A gun its unit keeps switched off has a toggle.
        if not gun:CanFire() and bp.General.ToggleCaps and bp.General.ToggleCaps.RULEUTC_WeaponToggle then
            unit:SetScriptBit('RULEUTC_WeaponToggle', true)
        end
        gun:SetEnabled(true)
        local flat = math.max((w.MinRadius or 0) + 4, math.min(w.MaxRadius * 0.6, 40))
        -- What the weapon is for: a ship, a building or an aircraft.
        caps = caps[naval and 'Water' or 'Land'] or ''
        local airy = not string.find(caps, 'Land') and not string.find(caps, 'Water') and string.find(caps, 'Air')
        local tid = airy and 'uea0107' or (naval and 'ues0103') or 'ueb1101'
        local target = CreateUnitHPR(tid, 'ARMY_2', x, GetSurfaceHeight(x, z + flat), z + flat, 0, 0, 0)
        target:SetCanTakeDamage(false)
        target:SetFireState(1)
        target:DisableIntel('Jammer')  -- the frigate is a jammer, and guns take its false blips
        if not airy and target:GetBlueprint().Physics.MotionType ~= 'RULEUMT_None' then target:SetImmobile(true) end
        local fired
        -- The engine asks for the shot when it is in range, in the arc and aimed.
        gun.OnFire = function(self)
            fired = true
            return getmetatable(self).OnFire(self)
        end
        local function hold(tick)
            if airy and math.mod(tick, 10) == 1 then
                IssueClearCommands({ target })
                IssueMove({ target }, { x, GetSurfaceHeight(x, z + flat), z + flat })
            end
        end
        local rate = motion == 'RULEUMT_Hover' and bp.Physics.TurnFacingRate or bp.Physics.TurnRate
        local limit = 1800 / rate + 10 * (w.TargetCheckInterval or 3) + 120
        local n = 0
        while not fired and n < limit do
            WaitTicks(1)
            n = n + 1
            hold(n)
        end
        local name = case.id .. ' ' .. w.Label
        if fired then
            worst = math.max(worst, n)
        else
            table.insert(silent, name .. ' ' .. tid .. ' at ' .. flat .. ' has ' .. tostring(gun:GetCurrentTarget() == target) .. ', ' .. degrees(unit, target) .. ' off')
        end
        -- A tube or a wide turret may fire before the body is round (retail's
        -- fire check, 0x006db700, does not ask), but round it comes.
        local arc, angle = w.SlavedToBodyArcRange or 1, bp.AI.AttackAngle or 0
        local off, before = degrees(unit, target)
        for i = 1, 60 do
            before = off
            hold(i * 10 + 1)
            WaitTicks(5)
            off = degrees(unit, target)
            if i > 4 and math.abs(off - before) < 0.5 then break end
        end
        local good = off <= arc + 3
        if angle > 0 then good = math.abs(off - angle) < 3 end
        if not good then table.insert(askew, name .. ' ' .. off .. ' of ' .. (angle > 0 and angle or arc)
            .. ', on layer ' .. unit:GetCurrentLayer() .. (gun:GetCurrentTarget() == target and '' or ', without the target')) end
        unit:Destroy()
        target:Destroy()
        WaitTicks(2)
    end
    LOG('SLAVED silent: ', table.concat(silent, ' | '))
    LOG('SLAVED askew: ', table.concat(askew, ' | '))
    gate.row(table.getn(list) > 30, table.getn(list) .. ' weapons')
    gate.row(table.getn(silent) == 0, table.getn(silent) .. ' never fire; the slowest of the others takes ' .. worst .. ' ticks')
gate.row(table.getn(askew) == 0, table.getn(askew) .. ' do not come to rest within the arc, or at AttackAngle')

    -- Under way a tracked unit looks where it goes and a hovering one at its
    -- target, on the same path (0x006c8c4f). Without a target both look ahead.
    local x, z = lx + 8, lz + 40
    local function drive(id, armed)
        local unit = CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, math.pi / 2, 0)
        unit:SetCanTakeDamage(false)
        local gun, fired = unit:GetWeapon(1), 0
        local target = armed and CreateUnitHPR('ueb1101', 'ARMY_2', x + 24, GetSurfaceHeight(x + 24, z - 12), z - 12, 0, 0, 0)
        if target then target:SetCanTakeDamage(false) end
        gun.OnFire = function(self)
            if unit:IsMoving() then fired = fired + 1 end
            return getmetatable(self).OnFire(self)
        end
        IssueMove({ unit }, { x + 48, GetSurfaceHeight(x + 48, z), z })
        local facing, n, wide = 0, 0, 0
        for tick = 1, 400 do
            WaitTicks(1)
            local p = unit:GetPosition()
            wide = math.max(wide, math.abs(p[3] - z))
            -- Abreast of the target, where ahead and at it are far apart.
            if target and p[1] > x + 20 and p[1] < x + 28 then
                facing = facing + degrees(unit, target)
                n = n + 1
            end
            if tick > 10 and not unit:IsMoving() then break end
        end
        local there, heading = unit:GetPosition()[1] - x, unit:GetHeading()
        unit:Destroy()
        if target then target:Destroy() end
        WaitTicks(2)
        return n > 0 and facing / n or -1, fired, there, wide, heading
    end
    local off, fired, there, wide = drive('ual0201', true)
    gate.row(off >= 0 and off < 15 and fired > 0, 'an Aurora under way is ' .. off .. ' degrees off its target and fires ' .. fired .. ' times')
    gate.row(there > 46 and wide < 2, 'and comes ' .. there .. ' of 48 along, ' .. wide .. ' beside the line')
    off, fired, there = drive('ual0103', true)
    gate.row(off > 60 and there > 46, 'a Fervor under way is ' .. off .. ' degrees off it')
    local _, _, _, _, heading = drive('ual0201', false)
    gate.row(math.abs(heading - math.pi / 2) < 0.1, 'with nothing to shoot at an Aurora looks ahead: ' .. heading)
    gate.done()
end)
