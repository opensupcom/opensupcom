-- AboveWaterTargetsOnly asks a unit on the seabed whether one of its target bones stands above
-- the water (exe 0x006dc048). A gun shoots a commander that wades and leaves one alone that is
-- under.
gate.want = 5
gate.ticks = 2500

local function depth(x, z) return GetSurfaceHeight(x, z) - GetTerrainHeight(x, z) end

-- A spot whose depth is in [lo, hi] for a while around, with open water 26 off.
local function spot(lo, hi)
    for z = 60, 960, 4 do
        for x = 60, 960, 4 do
            local good = true
            for dz = -2, 2, 2 do
                for dx = -2, 2, 2 do
                    local d = depth(x + dx, z + dz)
                    good = good and d >= lo and d <= hi
                end
            end
            if good then
                for _, way in { { 26, 0 }, { -26, 0 }, { 0, 26 }, { 0, -26 } } do
                    if depth(x + way[1], z + way[2]) > 3 and depth(x + way[1] / 2, z + way[2] / 2) > 0.2 then
                        return x, z, x + way[1], z + way[2]
                    end
                end
            end
        end
    end
    error('no spot between ' .. lo .. ' and ' .. hi)
end

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

local function trial(lo, hi)
    local x, z, sx, sz = spot(lo, hi)
    local wader = place('uel0001', 'ARMY_2', x, z)
    wader:SetFireState(1)
    local ship = place('ues0201', 'ARMY_1', sx, sz)
    local gun
    for i = 1, ship:GetWeaponCount() do
        local w = ship:GetWeapon(i)
        if w:GetBlueprint().Label == 'FrontTurret01' then gun = w else w:SetEnabled(false) end
    end
    local only = gun:GetBlueprint().AboveWaterTargetsOnly
    local aimed = 0
    for _ = 1, 200 do
        WaitTicks(1)
        if gun:GetCurrentTarget() == wader then aimed = aimed + 1 end
    end
    local lost = wader:GetMaxHealth() - wader:GetHealth()
    local layer = wader:GetCurrentLayer()
    ship:Destroy()
    wader:Destroy()
    WaitTicks(5)
    return only, layer, aimed, lost, depth(x, z)
end

ForkThread(function()
    WaitTicks(1)
    local only, layer, aimed, lost, d = trial(0.4, 1.0)
    gate.row(only and layer == 'Seabed', 'the gun is for targets above the water; the commander stands ' .. d .. ' deep on ' .. layer)
    gate.row(aimed > 100, 'the gun aimed at the one that wades in ' .. aimed .. ' of 200 ticks')
    gate.row(lost > 0, 'and cost it ' .. lost)
    only, layer, aimed, lost, d = trial(8, 40)
    gate.row(layer == 'Seabed' and aimed == 0, 'at one that is ' .. d .. ' down in ' .. aimed)
    gate.row(lost == 0, 'and cost it ' .. lost)
    gate.done()
end)
