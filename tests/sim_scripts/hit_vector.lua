-- What OnDamage is told of where a hit came from is the way from there to the middle of what
-- was hit (exe 0x0073f8fe, 0x0073e782), a vector with x, y and z. A shield draws the hit by it:
-- that far out, against that direction. The Aeon shield disruptor names a place without them, {
-- 0, 0, 0 }.
gate.want = 7
gate.ticks = 2000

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
    SetAlliance(1, 2, 'Enemy') SetAlliance(2, 1, 'Enemy')
    for _, brain in { ArmyBrains[1], ArmyBrains[2] } do
        brain:GiveStorage('Energy', 1000000)
        brain:GiveResource('Energy', 1000000)
    end
    local x, z = site(64)
    gate.watch(x + 32, z + 32, 60)
    WaitTicks(5)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- What it is told, and where the hit was drawn.
    local function hear(thing)
        local heard, shipped = { n = 0 }, thing.OnDamage
        thing.OnDamage = function(self, by, amount, vector, kind)
            heard.n, heard.v = heard.n + 1, vector
            return shipped(self, by, amount, vector, kind)
        end
        return heard
    end
    local function near(v, a, b)
        return v and v.x and math.abs(v.x - (a[1] - b[1])) < 0.01 and math.abs(v.y - (a[2] - b[2])) < 0.01
            and math.abs(v.z - (a[3] - b[3])) < 0.01 and v[1] == v.x and v[3] == v.z
    end

    local dome = place('ueb4202', 'ARMY_2', 32, 40)
    WaitTicks(100)
    local shield = dome.MyShield
    local heard = hear(shield)
    local tank = place('uel0201', 'ARMY_1', 5, 5)
    WaitTicks(2)
    local at, from = shield:GetPosition(), { x + 20, GetSurfaceHeight(x + 20, z + 20) + 3, z + 20 }
    Damage(tank, from, shield, 10, 'Normal')
    gate.row(heard.n == 1 and near(heard.v, at, from), 'a shield is told the way the hit came')
    Damage(tank, { 0, 0, 0 }, shield, 10, 'Normal')
    gate.row(heard.n == 2 and near(heard.v, at, { 0, 0, 0 }), 'also from a place without x, y and z')
    DamageArea(tank, from, 30, 10, 'Normal', false)
    gate.row(heard.n == 3 and near(heard.v, at, from), 'and by a blast')
    local wall = place('ueb5101', 'ARMY_2', 8, 50)
    WaitTicks(2)
    local told, spot = hear(wall), { x + 8, GetSurfaceHeight(x + 8, z + 50), z + 47 }
    DamageArea(tank, spot, 5, 1, 'Normal', false)
    gate.row(told.n == 1 and near(told.v, wall:GetPosition(), spot), 'a building in a blast is told the same')

    -- The effect stands where the shot struck, on the dome.
    local drawn = {}
    local shipped = shield.CreateImpactEffect
    shield.CreateImpactEffect = function(self, vector)
        table.insert(drawn, math.sqrt(vector[1] * vector[1] + vector[2] * vector[2] + vector[3] * vector[3]))
        return shipped(self, vector)
    end
    tank:Destroy()
    WaitTicks(2)
    tank = place('uel0201', 'ARMY_1', 32, 23) -- it reaches 18
    for _ = 1, 200 do
        if table.getn(drawn) > 0 then break end
        WaitTicks(1)
    end
    local radius = shield.Size / 2
    gate.row(drawn[1] and math.abs(drawn[1] - radius) < 2.5, 'a shot is drawn ' .. tostring(drawn[1]) .. ' from the middle of a dome of ' .. radius)
    tank:Destroy()
    WaitTicks(20)
    local before = heard.n
    local disruptor = place('dal0310', 'ARMY_1', 32, 4)
    for _ = 1, 400 do
        if heard.n >= before + 2 then break end
        WaitTicks(1)
    end
    gate.row(heard.n >= before + 2, 'a shield disruptor hits it ' .. heard.n - before .. ' times')
    WaitTicks(60)
    gate.row(not dome:IsDead(), 'and nothing of it dies')
    gate.done()
end)
