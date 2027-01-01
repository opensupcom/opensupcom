-- What drives, walks or swims with SetSpeedMult below 1 is slowed down twice: the limit has the
-- multiplier in it (exe 0x006b0442) and is multiplied by it once more on the way (Moho 0x1027ab20).
-- FAF's SlowHoverLandUnit.lua says so. Above 1 it counts once, because MaxSpeed is a limit as well.
--
-- First a tank with multipliers of ours, then every unit of the game whose script gives it one. What
-- its script says is heard here, and compared with how fast it goes, with that and with 1.
gate.want = 14
gate.ticks = 12000

local units = {
    { 'uel0203', 'sea' }, { 'xal0203', 'sea' }, { 'xsl0203', 'sea' }, { 'url0203', 'sea' }, { 'xrl0403', 'sea' },
    { 'xss0201', 'sea', dives = true }, { 'xsb3202', 'sea', dives = true },
    { 'urs0201', 'land' }, { 'xsl0305', 'land', snipes = true },
}

local function counts(multiplier) return multiplier < 1 and multiplier * multiplier or multiplier end

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    local x, z
    for tz = 60, 860, 20 do
        for tx = 60, 840, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 20, tz - 20, tx + 140, tz + 100)) or {}) == 0 then x, z = tx, tz end
        end
    end
    -- A strip of land and one of deep water, both level.
    FlattenMapRect(x - 10, z - 10, 140, 40, sea + 3)
    FlattenMapRect(x - 10, z + 30, 140, 60, sea - 12)
    for _, prop in GetReclaimablesInRect(Rect(x - 15, z - 15, x + 135, z + 95)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(10)
    local rows = { land = z + 10, sea = z + 60 }

    -- The most it covers in a second on its way to the other end.
    local function fastest(unit, where)
        local from = unit:GetPosition()[1]
        IssueClearCommands({ unit })
        IssueMove({ unit }, Vector(from < x + 60 and x + 112 or x + 8, 0, rows[where]))
        local places, best = {}, 0
        for tick = 1, 220 do
            WaitTicks(1)
            local p = unit:GetPosition()
            places[tick] = { p[1], p[3] }
            if tick > 10 then best = math.max(best, VDist2(p[1], p[3], places[tick - 10][1], places[tick - 10][2])) end
        end
        IssueClearCommands({ unit })
        WaitTicks(30)
        return best
    end

    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x + 8, sea + 3, rows.land, 0, math.pi / 2, 0)
    WaitTicks(5)
    local most = tank:GetBlueprint().Physics.MaxSpeed
    for _, multiplier in { 0.5, 0.8, 1, 1.25 } do
        tank:SetSpeedMult(multiplier)
        local speed = fastest(tank, 'land')
        gate.row(math.abs(speed / most - counts(multiplier)) < 0.02, 'a tank with a multiplier of ' .. multiplier .. ' goes at ' .. speed / most .. ' of its MaxSpeed')
    end
    tank:Destroy()

    local slowed = 0
    for _, entry in units do
        local id, where = entry[1], entry[2]
        local unit = CreateUnitHPR(id, 'ARMY_1', x + 8, GetSurfaceHeight(x + 8, rows[where]), rows[where], 0, math.pi / 2, 0)
        unit:SetCanBeKilled(false)
        WaitTicks(20)
        local multiplier
        local set = unit.SetSpeedMult
        unit.SetSpeedMult = function(self, value)
            multiplier = value
            set(self, value)
        end
        if entry.dives then
            -- Up and down again, for some are under water when they are made.
            for _ = 1, 2 do
                if not multiplier or unit:GetCurrentLayer() ~= 'Sub' then
                    IssueDive({ unit })
                    WaitTicks(150)
                end
            end
        elseif entry.snipes then
            if unit.SwitchMoveMode then unit:SwitchMoveMode(true) else unit:SetScriptBit('RULEUTC_WeaponToggle', true) end
        else
            unit:OnLayerChange(unit:GetCurrentLayer(), where == 'land' and 'Water' or 'Land')
        end
        WaitTicks(100) -- a ship has to stand up first
        unit.SetSpeedMult = nil
        most = unit:GetBlueprint().Physics.MaxSpeed
        if multiplier and multiplier ~= 1 then
            slowed = slowed + 1
            local own = fastest(unit, where)
            unit:SetSpeedMult(1)
            local full = fastest(unit, where)
            gate.row(full > 0 and math.abs(own / full - counts(multiplier)) < 0.02,
                id .. ' on layer ' .. unit:GetCurrentLayer() .. ' has ' .. multiplier .. ': it goes at ' .. own .. ', without at ' .. full .. ' (MaxSpeed ' .. most .. ')')
        else
            gate.row(true, id .. ' has no multiplier in this game: ' .. tostring(multiplier))
        end
        unit:Destroy()
        WaitTicks(5)
    end
    gate.row(slowed > 1, slowed .. ' units of the game get one from their script')
    gate.done()
end)
