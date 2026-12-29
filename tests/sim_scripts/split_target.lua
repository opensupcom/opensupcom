-- A projectile that splits hands its target on, as the Solace's torpedoes do when they enter
-- the water.
gate.want = 4
gate.ticks = 4000

-- A square of open water at least five deep.
local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    good = GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) >= 5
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
    local x, z = site(80)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local ship = place('ues0201', 'ARMY_2', 60, 40)
    ship:SetFireState(1)
    ship:SetCanBeKilled(false)
    local hits = 0
    local children = {}
    local class = import('/projectiles/AANTorpedoCluster01/AANTorpedoCluster01_script.lua').TypeClass
    local shipped = class.CreateChildProjectile or moho.projectile_methods.CreateChildProjectile
    class.CreateChildProjectile = function(self, bp)
        local child = shipped(self, bp)
        local at = child:GetPosition()
        local entry = { nearest = 1e9 }
        entry.start = VDist3(at, ship:GetPosition())
        table.insert(children, entry)
        ForkThread(function()
            while not child:BeenDestroyed() do
                entry.homes_on = entry.homes_on or child:GetTrackingTarget() -- a while after it is made
                entry.nearest = math.min(entry.nearest, VDist3(child:GetPosition(), ship:GetPosition()))
                WaitTicks(1)
            end
        end)
        return child
    end
    local bomber = place('xaa0306', 'ARMY_1', 5, 40)
    bomber:SetCanBeKilled(false)
    WaitTicks(20)
    IssueAttack({ bomber }, ship)
    for _ = 1, 1500 do
        if table.getn(children) > 0 then break end
        WaitTicks(1)
    end
    WaitTicks(10)
    bomber:Destroy() -- one pass is enough
    WaitTicks(110)
    local n, handed, closed, far = table.getn(children), 0, 0, 0
    for _, child in children do
        if child.homes_on == ship then handed = handed + 1 end
        if child.nearest < 6 then closed = closed + 1 end
        far = math.max(far, child.nearest)
    end
    gate.row(n >= 4, n .. ' torpedoes came of splitting')
    gate.row(n > 0 and handed == n, handed .. ' of them have the ship their parent was after')
    gate.row(n > 0 and closed >= n * 0.75, closed .. ' came within 6 of it, the farthest ended ' .. far .. ' away')
    gate.row(ship:GetHealth() < ship:GetMaxHealth(), 'the ship is hurt: ' .. ship:GetHealth() .. ' of ' .. ship:GetMaxHealth())
    gate.done()
end)
