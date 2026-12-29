-- Every unit a factory builds leaves it and ends where it was sent, so the factory never stands
-- still in the middle of its queue. A factory's roll-off point lies on the ogrids right beside
-- its footprint, so units have to come that close to the wall; vanilla's factory waits for the
-- order to end (RolloffBody, defaultunits.lua).
gate.want = 11
gate.ticks = 40000

-- Factory, what it builds, where from the factory it sends it, and how many.
local PLAN = {
    { 'ueb0101', 'uel0201' },
    { 'ueb0101', 'uel0105', { 14, 9 } },
    { 'urb0101', 'url0107', { 0, 5 } },
    { 'uab0101', 'ual0201', { -15, 2 } },
    { 'xsb0101', 'xsl0201', { 3, -14 } },
    { 'ueb0201', 'uel0202', { 14, 9 } },
    { 'ueb0303', 'ues0302', { 34, 16 }, 3 },
}
local ENGINEER = { ue = 'uel0105', ur = 'url0105', ua = 'ual0105', xs = 'xsl0105' }

-- Level dry ground w by d with nobody on it, further on in z than any found
-- before; or open water.
local below = 40
local function site(w, d, water)
    if water then
        for z = 40, 984 - d, 8 do
            for x = 40, 984 - w, 8 do
                local good = true
                for dz = 0, d, 4 do
                    for dx = 0, w, 4 do
                        if GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) < 6 then good = false break end
                    end
                    if not good then break end
                end
                if good then return x, z end
            end
        end
        error('no water')
    end
    for z = below, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 2 do
                for dx = 0, w, 2 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    if GetSurfaceHeight(x + dx, z + dz) ~= ground
                        or math.abs(ground - GetTerrainHeight(x, z)) > 0.5 then good = false break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x, z, x + w, z + d)) or {}) == 0 then
                below = z + d + 8
                return x, z
            end
        end
    end
    error('no site')
end
local function at(x, z) return { x, GetSurfaceHeight(x, z), z } end
local function place(bp, x, z)
    local p = at(x, z)
    return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    for _, army in ListArmies() do
        if army ~= 'ARMY_1' then SetAlliance('ARMY_1', army, 'Ally') end
    end
    local brain = GetArmyBrain('ARMY_1')
    brain:GiveStorage('MASS', 1e6)
    brain:GiveStorage('ENERGY', 1e7)
    local function pay()
        brain:GiveResource('MASS', 1e5)
        brain:GiveResource('ENERGY', 1e6)
    end
    -- Built by an engineer, because only then a building is on the map that the routes are made
    -- on.
    local function built(bp, x, z)
        for t = 1, 200 do
            pay()
            WaitTicks(2)
            for _, u in brain:GetListOfUnits(categories.FACTORY, false) do
                local p = u:GetPosition()
                if u:GetUnitId() == bp and VDist2(p[1], p[3], x, z) < 1 and u:GetFractionComplete() == 1 then return u end
            end
        end
        error('not built: ' .. bp)
    end
    local function build(bp, x, z)
        local engineer = place(ENGINEER[string.sub(bp, 1, 2)], x - 9, z)
        engineer:SetBuildRate(20000)
        pay()
        IssueBuildMobile({ engineer }, at(x, z), bp, {})
        local unit = built(bp, x, z)
        engineer:Destroy()
        return unit
    end
    -- Whether the ogrids of the unit's footprint touch the building's.
    local function on(u, building)
        local p, q = u:GetPosition(), building:GetPosition()
        local a, b = u:GetBlueprint().Footprint, building:GetBlueprint().Footprint
        return math.abs(p[1] - q[1]) < (a.SizeX + b.SizeX) / 2 - 0.501
            and math.abs(p[3] - q[3]) < (a.SizeZ + b.SizeZ) / 2 - 0.501
    end

    local factories = {}
    local facing = { seen = 0, worst = 0 }
    for i, plan in PLAN do
        local naval = string.sub(plan[2], 3, 3) == 's'
        local x, z = site(naval and 104 or 40, naval and 72 or 40, naval)
        x, z = x + (naval and 36 or 20.5), z + (naval and 36 or 20.5)
        local f
        if plan[1] == 'ueb0201' then -- no engineer builds one, it is upgraded to
            f = build('ueb0101', x, z)
            f:SetBuildRate(20000)
            IssueUpgrade({ f }, plan[1])
            f = built(plan[1], x, z)
        else
            f = naval and place(plan[1], x, z) or build(plan[1], x, z)
        end
        f:SetBuildRate(naval and 3000 or 80)
        f.count = plan[4] or 20
        f.made, f.pauses = {}, {}
        local started, finished = f.OnStartBuild, f.OnStopBuild
        f.OnStartBuild = function(self, u, order)
            started(self, u, order)
            if self.since then table.insert(self.pauses, GetGameTick() - self.since) end
        end
        f.OnStopBuild = function(self, u, order)
            finished(self, u, order)
            table.insert(self.made, u)
            -- What stands on the pad turns with it, as a rule to face its way out.
            if self.BuildBoneRotator then
                local off = math.abs(math.mod(u:GetHeading() * 180 / math.pi - self.BuildBoneRotator:GetCurrentAngle() + 1260, 360) - 180)
                facing.seen, facing.worst = facing.seen + 1, math.max(facing.worst, off)
            end
            self.since = GetGameTick()
        end
        if plan[3] then
            f.sent = at(x + plan[3][1], z + plan[3][2])
            IssueClearFactoryCommands({ f })
            IssueFactoryRallyPoint({ f }, f.sent)
        end
        IssueBuildFactory({ f }, plan[2], f.count)
        factories[i] = f
    end
    local waited, building = 0, 0
    repeat
        WaitTicks(11)
        waited = waited + 10
        pay()
        building = 0
        for _, f in factories do building = building + table.getn(f:GetCommandQueue()) end
    until building == 0 or waited > 8000
    WaitTicks(300)

    for i, f in factories do
        local left, inside, off = 0, 0, 0
        for _, u in f.made do
            left = left + table.getn(u:GetCommandQueue())
            if on(u, f) then inside = inside + 1 end
            local p = u:GetPosition()
            if f.sent then off = off + VDist2(p[1], p[3], f.sent[1], f.sent[3]) / f.count end
        end
        -- The factory waits until the unit is off it: fifteen times as long as
        -- the way there takes at top speed is plenty.
        local bp, longest = GetUnitBlueprintByName(PLAN[i][2]), 0
        for _, pause in f.pauses do longest = math.max(longest, pause) end
        local way = VDist2(0, 0, f:GetBlueprint().Physics.RollOffPoints[1].X, f:GetBlueprint().Physics.RollOffPoints[1].Z)
        local limit = 15 * 10 * way / bp.Physics.MaxSpeed
        local crowd = 6 * bp.Footprint.SizeX
        gate.row(table.getn(f.made) == f.count and left == 0 and inside == 0 and off < crowd and longest < limit,
            string.format('%s made %d of %d %s and waited %d ticks at most (limit %d); %d orders left, %d still on the factory, %.1f from where they were sent',
                PLAN[i][1], table.getn(f.made), f.count, PLAN[i][2], longest, limit, left, inside, off))
    end

    gate.row(facing.seen > 100 and facing.worst < 2, facing.seen .. ' units come off a pad that turns, at most ' .. facing.worst .. ' degrees off its bone')

    -- From one side of a factory to the roll-off point on the other.
    local x, z = site(40, 40)
    local cx, cz = x + 20.5, z + 20.5
    build('ueb0101', cx, cz)
    local STARTS = { { -0.9, -2.52 }, { 1.17, 2.51 }, { -2.52, 1.7 }, { 2.6, -2.6 }, { 0.3, 2.51 }, { -2.6, -1.2 } }
    local arrived, walks, worst = 0, 0, 0
    for _, start in STARTS do
        for side = -3, 3, 6 do
            local u = place('uel0201', cx + start[1], cz + start[2])
            IssueMove({ u }, at(cx + side, cz))
            local ticks = 0
            repeat WaitTicks(6) ticks = ticks + 5 until table.getn(u:GetCommandQueue()) == 0 or ticks > 300
            local p = u:GetPosition()
            walks = walks + 1
            if ticks <= 300 and VDist2(p[1], p[3], cx + side, cz) < 1 then arrived = arrived + 1 end
            worst = math.max(worst, ticks)
            u:Destroy()
        end
    end
    gate.row(arrived == walks, arrived .. ' of ' .. walks .. ' walks along a factory arrive, the longest after ' .. worst .. ' ticks')

    -- A unit that stands inside a building may leave it, on any side.
    local out = 0
    for _, way in { { 9, 0 }, { -9, 3 }, { 2, 9 }, { 0, -9 } } do
        local u = place('uel0201', cx + 0.2, cz - 0.3)
        IssueMove({ u }, at(cx + way[1], cz + way[2]))
        WaitTicks(100)
        local p = u:GetPosition()
        if VDist2(p[1], p[3], cx + way[1], cz + way[2]) < 1 then out = out + 1 end
        u:Destroy()
    end
    gate.row(out == 4, out .. ' of 4 units walk out of the middle of a factory')

    -- Orders given to units that stand right at the wall. A cell of the route map is two ogrids
    -- wide, so there are four ways for a factory to lie on it; the one above is the first.
    local done, orders = 0, 0
    for _, shift in { { 1, 0 }, { 0, 1 }, { 1, 1 } } do
        local x, z = site(40, 40)
        local cx, cz = x + 20.5 + shift[1], z + 20.5 + shift[2]
        build('ueb0101', cx, cz)
        for along = -1.98, 1.98, 0.99 do
            for _, start in { { along, 2.62 }, { along, -2.62 }, { 2.62, along }, { -2.62, along } } do
                for _, way in { { 0, 9 }, { 9, 1 }, { 0, -9 } } do
                    local u = place('uel0201', cx + start[1], cz + start[2])
                    IssueMove({ u }, at(cx + way[1], cz + way[2]))
                    local ticks = 0
                    repeat WaitTicks(6) ticks = ticks + 5 until table.getn(u:GetCommandQueue()) == 0 or ticks > 250
                    local p = u:GetPosition()
                    orders = orders + 1
                    if ticks <= 250 and VDist2(p[1], p[3], cx + way[1], cz + way[2]) < 1 then done = done + 1 end
                    u:Destroy()
                end
            end
        end
    end
    gate.row(orders == 180 and done == orders, done .. ' of ' .. orders .. ' units standing at the wall of a factory go where they are sent')
    gate.done()
end)
