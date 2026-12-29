-- Only an aircraft in the air falls when it is killed, and tells its script of the ground (exe
-- 0x006c5bb6). One on the ground dies there, and one in a factory's hands. What is killed while
-- it is built is not built on: the build has failed, and the factory begins the order again
-- (0x00601447).
gate.want = 11
gate.ticks = 6000

-- Level ground, `size` across.
local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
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
    for _, kind in { 'Mass', 'Energy' } do
        brain:GiveStorage(kind, 1000000)
        brain:GiveResource(kind, 1000000)
    end
    local x, z = site(64)
    WaitTicks(5)
    for _, prop in GetReclaimablesInRect(Rect(x, z, x + 64, z + 64)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function wrecks(dx, dz)
        local n = 0
        for _, prop in GetReclaimablesInRect(Rect(x + dx - 6, z + dz - 6, x + dx + 6, z + dz + 6)) or {} do
            if IsProp(prop) then n = n + 1 end
        end
        return n
    end
    -- How often it hits the ground on the way out.
    local function dies(plane, falls)
        local hits, shipped = 0, plane.OnImpact
        plane.OnImpact = function(self, with, other)
            hits = hits + 1
            return shipped(self, with, other)
        end
        plane.DestroyNoFallRandomChance = falls and 1 or 0 -- vanilla's name for the chance that it falls
        plane:Kill()
        local tick = within(300, function() return plane:BeenDestroyed() end)
        return hits, tick
    end

    local landed = place('uea0102', 10, 10)
    within(600, function() return landed:GetCurrentLayer() == 'Land' end)
    local layer = landed:GetCurrentLayer()
    local hits, tick = dies(landed)
    gate.row(layer == 'Land' and hits == 0, 'one killed on the ground (' .. layer .. ') hits it ' .. hits .. ' times')
    gate.row(tick and wrecks(10, 10) == 1, 'and is gone after ' .. tostring(tick) .. ' ticks, with ' .. wrecks(10, 10) .. ' wreck')

    local flying = place('uea0102', 40, 10)
    WaitTicks(5)
    IssueMove({ flying }, { x + 40, 0, z + 50 })
    within(200, function() return flying:GetCurrentLayer() == 'Air' and flying:GetPosition()[2] > GetSurfaceHeight(x + 40, z + 20) + 8 end)
    layer = flying:GetCurrentLayer()
    hits, tick = dies(flying, true)
    gate.row(layer == 'Air' and hits > 0, 'one killed in flight hits it ' .. hits .. ' times')
    gate.row(tick, 'and is gone after ' .. tostring(tick) .. ' ticks')

    local plant, helper = place('ueb0102', 30, 40), place('uel0105', 42, 40)
    WaitTicks(5)
    IssueGuard({ helper }, plant)
    IssueBuildFactory({ plant }, 'uea0102', 1)
    -- Vanilla's script has two ways for it to die, and waits for the ground in one.
    for _, falls in { true, false } do
        local product
        within(600, function()
            product = plant.UnitBeingBuilt
            return product and not product:BeenDestroyed() and product:GetFractionComplete() > 0.2
        end)
        local done, most = product:GetFractionComplete(), 0
        local watch = ForkThread(function()
            while not product:BeenDestroyed() do
                most = math.max(most, product:GetFractionComplete())
                WaitTicks(1)
            end
        end)
        hits, tick = dies(product, falls)
        KillThread(watch)
        gate.row(done < 1 and hits == 0 and most <= done + 0.02, 'one ' .. math.floor(100 * done)
            .. ' percent built hits it ' .. hits .. ' times and gets to ' .. math.floor(100 * most) .. ' percent')
        gate.row(tick and tick < 60, 'and is gone after ' .. tostring(tick) .. ' ticks')
        local again = within(60, function()
            local next = plant.UnitBeingBuilt
            return next and next ~= product and not next:IsDead() and plant:IsUnitState('Building')
        end)
        gate.row(again and table.getn(plant:GetCommandQueue()) == 1, 'the factory begins again after ' .. tostring(again) .. ' ticks')
    end
    within(1500, function() return table.getn(plant:GetCommandQueue()) == 0 end)
    local made = ArmyBrains[1]:GetListOfUnits(categories.uea0102, false)
    gate.row(table.getn(made) == 1 and made[1]:GetFractionComplete() == 1, 'and finishes the third')
    gate.done()
end)
