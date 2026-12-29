-- A structure stands on the layer it was built on, not always on Land. Torpedo launchers have
-- targets on layer Water only; and a structure on Land flattens the ground under it.
local launchers = {
    { 'uel0105', 'ueb2109' }, { 'uel0208', 'ueb2205' },
    { 'ual0105', 'uab2109' }, { 'ual0208', 'uab2205' },
    { 'url0105', 'urb2109' }, { 'url0208', 'urb2205' },
    { 'xsl0105', 'xsb2109' }, { 'xsl0208', 'xsb2205' },
}
local harms = __blueprints.xrb2309 and 2 or 0
gate.want = 3 + table.getn(launchers) + harms
gate.ticks = 9000

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
-- A square of open water at least five deep, or of level dry ground.
local function site(size, water)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 1000000)
    brain:GiveStorage('Energy', 10000000)

    local x, z = site(60, true)
    local function build(engineer_bp, bp)
        local at = { x + 20, GetSurfaceHeight(x + 20, z + 30), z + 30 }
        local depth = at[2] - GetTerrainHeight(at[1], at[3])
        local engineer = place(engineer_bp, 'ARMY_1', at[1] - 6, at[3])
        WaitTicks(3)
        engineer:SetBuildRate(3000)
        IssueBuildMobile({ engineer }, at, bp, {})
        local built
        for _ = 1, 300 do
            built = built or engineer.UnitBeingBuilt
            if built and built:GetFractionComplete() == 1 then break end
            brain:GiveResource('Mass', 1000000)
            brain:GiveResource('Energy', 10000000)
            WaitTicks(1)
        end
        engineer:Destroy()
        return built, at[2] - GetTerrainHeight(at[1], at[3]) - depth
    end

    for _, pair in launchers do
        local launcher, raised = build(pair[1], pair[2])
        local layer = launcher and launcher:GetCurrentLayer()
        local shots, waited = 0, 0
        if launcher then
            local weapon = launcher:GetWeapon(1)
            local shipped = weapon.OnWeaponFired
            weapon.OnWeaponFired = function(self)
                shots = shots + 1
                return shipped(self)
            end
        end
        local ship = place('ues0103', 'ARMY_2', x + 44, z + 30)
        ship:SetFireState(1)
        while launcher and waited < 300 and shots == 0 do
            WaitTicks(5)
            waited = waited + 5
        end
        gate.row(layer == 'Water' and shots > 0 and math.abs(raised) < 1,
            pair[2] .. ' in open water: layer ' .. tostring(layer) .. ', ' .. shots
            .. ' shots at a ship 24 away after ' .. waited .. ' ticks, water depth changed by ' .. raised)
        if not ship:BeenDestroyed() then ship:Destroy() end
        if launcher then launcher:Destroy() end
        WaitTicks(3)
    end

    local extractor = place('ueb1103', 'ARMY_1', x + 20, z + 30)
    local p = extractor:GetPosition()
    gate.row(extractor:GetCurrentLayer() == 'Seabed' and p[2] == GetTerrainHeight(p[1], p[3]),
        'an extractor, which may be built on land and seabed, is on ' .. extractor:GetCurrentLayer())
    local tower = place('ueb2304', 'ARMY_1', x + 40, z + 30)
    local wx, wz = site(20, false)
    local dry = place('ueb2304', 'ARMY_1', wx + 10, wz + 10)
    gate.row(tower:GetCurrentLayer() == 'Water' and dry:GetCurrentLayer() == 'Land',
        'a tower for land and water is on ' .. tower:GetCurrentLayer() .. ' at sea and on ' .. dry:GetCurrentLayer() .. ' ashore')
    local factory = place('ueb0103', 'ARMY_1', x + 40, z + 50)
    gate.row(factory:GetCurrentLayer() == 'Water', 'a naval factory is on ' .. factory:GetCurrentLayer())

    -- FAF's HARMS hangs on a projectile that sinks, when it is finished and when it is
    -- killed, and nothing takes it up again.
    if harms > 0 then
        local turret = place('xrb2309', 'ARMY_1', x + 20, z + 50)
        local surface, floor = GetSurfaceHeight(x + 20, z + 50), GetTerrainHeight(x + 20, z + 50)
        local function follow(ticks)
            local low, up = surface, 0
            local was = surface
            for _ = 1, ticks do
                WaitTicks(1)
                if turret:BeenDestroyed() then break end
                local y = turret:GetPosition()[2]
                low, up, was = math.min(low, y), math.max(up, y - was), y
            end
            return low, up, was
        end
        local low, up, stays = follow(100)
        gate.row(low < surface - 1 and up < 0.01 and stays == low, 'the HARMS sinks to ' .. surface - low
            .. ' under water, and stays there')
        turret:Kill()
        local _, up, last = follow(600)
        gate.row(turret:BeenDestroyed() and up < 0.01 and last - floor < 1, 'killed, it goes down to ' .. last - floor
            .. ' over the bottom from ' .. low - floor)
    end
    gate.done()
end)
