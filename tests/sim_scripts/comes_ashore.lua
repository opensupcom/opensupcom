-- What floats and walks (RULEUMT_AmphibiousFloating) may take its time between the two,
-- Physics.LayerTransitionDuration: it goes from how it lay to how it will lie bit by bit (exe
-- 0x006c9af0), as the Cybran destroyer does on a beach.
gate.want = 2
gate.ticks = 3000

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    local x, z
    for tz = 100, 860, 20 do
        for tx = 100, 800, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 20, tz - 20, tx + 140, tz + 80)) or {}) == 0 then x, z = tx, tz end
        end
    end
    -- A bay with a beach in the west that rises one in five.
    FlattenMapRect(x - 30, z - 30, 190, 120, sea + 3)
    for i = 0, 119 do
        FlattenMapRect(x + i, z, 1, 60, sea + 3 - 0.2 * math.max(0, math.min(60, i - 36)))
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 125, z + 65)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(5)

    local ship = CreateUnitHPR('urs0201', 'ARMY_1', x + 80, sea, z + 30, 0, 0, 0)
    -- FAF's keeps to the water until it is told to walk.
    if ship:TestToggleCaps('RULEUTC_WeaponToggle') and ship:GetBlueprint().AltFootprint then
        WaitTicks(5)
        ship:SetScriptBit('RULEUTC_WeaponToggle', true)
        ship:SetScriptBit('RULEUTC_WeaponToggle', false)
    end
    local takes = ship:GetBlueprint().Physics.LayerTransitionDuration * 10
    WaitTicks(5)
    for _, way in { { 20, 'ashore', 'Land' }, { 90, 'afloat', 'Water' } } do
        IssueMove({ ship }, { x + way[1], GetSurfaceHeight(x + way[1], z + 30), z + 30 })
        for _ = 1, 600 do
            WaitTicks(1)
            if ship:GetCurrentLayer() == way[3] then break end
        end
        -- Its nose, in degrees, for as long as that takes and a little longer.
        local _, up = ship:GetBoneDirection(0)
        local first = math.asin(up) * 180 / math.pi
        local last, jump, height, rise, half = first, 0, ship:GetPosition()[2], 0, nil
        for t = 1, takes do
            WaitTicks(1)
            _, up = ship:GetBoneDirection(0)
            local nose, y = math.asin(up) * 180 / math.pi, ship:GetPosition()[2]
            jump, rise = math.max(jump, math.abs(nose - last)), math.max(rise, math.abs(y - height))
            last, height = nose, y
            if t == takes / 2 then half = nose end
        end
        local turned = last - first
        gate.row(math.abs(turned) > 8 and math.abs(half - first - turned / 2) < 2 and jump < 1.5 and rise < 0.15,
            string.format('%s in %d ticks: from %.1f by %.1f to %.1f degrees, %.1f and %.2f of height a tick at most',
                way[2], takes, first, half, last, jump, rise))
        for _ = 1, 300 do
            WaitTicks(1)
            if table.getn(ship:GetCommandQueue()) == 0 then break end
        end
    end
    gate.done()
end)
