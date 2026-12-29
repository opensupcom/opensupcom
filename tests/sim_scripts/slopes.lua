-- What drives, walks or hovers stands at the mean height of its four corners and lies on the
-- slope between them (CUnitMotion::SnapToGround, exe 0x006c8090). With Physics.StandUpright it
-- stays upright, and it and Physics.SinkLower stand lower by a quarter of what the ground
-- differs. A hovering one floats at its Elevation. The expected heights and slopes are worked
-- out here, from the map and the blueprints.
gate.want = 10
gate.ticks = 1500

local function turned(q, x, y, z) -- q is { x, y, z, w }
    local a, b, c, w = q[1], q[2], q[3], q[4]
    local tx, ty, tz = 2 * (b * z - c * y), 2 * (c * x - a * z), 2 * (a * y - b * x)
    return x + w * tx + b * tz - c * ty, y + w * ty + c * tx - a * tz, z + w * tz + a * ty - b * tx
end

-- Height and normal of the place where it is, and how much the ground differs there.
local function ground(unit)
    local bp, at, q = unit:GetBlueprint(), unit:GetPosition(), unit:GetOrientation()
    local hovers = bp.Physics.MotionType == 'RULEUMT_Hover'
    local height = hovers and GetSurfaceHeight or GetTerrainHeight
    local h = 2 * math.atan2(q[2], q[4]) -- its turn without the slope
    local c = {}
    for k, side in { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } } do
        local x, z = side[1] * bp.SizeX / 2, side[2] * bp.SizeZ / 2
        local dx, dz = x * math.cos(h) + z * math.sin(h), z * math.cos(h) - x * math.sin(h)
        c[k] = { dx, height(at[1] + dx, at[3] + dz), dz }
    end
    local function minus(a, b) return a[1] - b[1], a[2] - b[2], a[3] - b[3] end
    local ax, ay, az = minus(c[4], c[2])
    local bx, by, bz = minus(c[3], c[1])
    local nx, ny, nz = ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx
    local n = math.sqrt(nx * nx + ny * ny + nz * nz)
    local middle = GetTerrainHeight(at[1], at[3])
    return (c[1][2] + c[2][2] + c[3][2] + c[4][2]) / 4, { nx / n, ny / n, nz / n },
        math.max(c[1][2], c[2][2], c[3][2], c[4][2], middle) - math.min(c[1][2], c[2][2], c[3][2], c[4][2], middle)
end
local function up(unit) return { turned(unit:GetOrientation(), 0, 1, 0) } end
local function degrees(a, b)
    return math.deg(math.acos(math.min(1, a[1] * b[1] + a[2] * b[2] + a[3] * b[3])))
end

ForkThread(function()
    WaitTicks(1)
    -- A dry hillside that a tank can climb, and level ground.
    local function find(test)
        for z = 60, 960, 5 do
            for x = 60, 960, 5 do
                local good = true
                for dz = -6, 6, 3 do
                    for dx = -6, 6, 3 do
                        local g = GetTerrainHeight(x + dx, z + dz)
                        good = good and GetSurfaceHeight(x + dx, z + dz) == g
                            and test(g - GetTerrainHeight(x, z), dx, dz)
                    end
                end
                if good and table.getn(GetUnitsInRect(Rect(x - 12, z - 12, x + 12, z + 12)) or {}) == 0 then
                    for _, prop in GetReclaimablesInRect(Rect(x - 12, z - 12, x + 12, z + 12)) or {} do
                        if IsProp(prop) then prop:Destroy() end
                    end
                    return x, z
                end
            end
        end
        error('no place')
    end
    local hx, hz = find(function(rise, dx) return dx == 0 or (rise / dx > 0.18 and rise / dx < 0.5) end)
    local fx, fz = find(function(rise) return rise == 0 end)
    local function place(bp, x, z)
        return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    local tank, walker, floater = place('uel0201', hx, hz), place('ual0106', hx, hz + 5), place('ual0201', hx, hz - 5)
    local level = place('uel0201', fx, fz)
    WaitTicks(10)

    local height, normal = ground(tank)
    local slope = degrees(normal, { 0, 1, 0 })
    gate.row(slope > 5 and degrees(up(tank), normal) < 0.2,
        'a tank lies on a slope of ' .. slope .. ' degrees, off by ' .. degrees(up(tank), normal))
    gate.row(math.abs(tank:GetPosition()[2] - height) < 0.001, 'at the mean height of its corners')
    local _, _, spread = ground(walker)
    height, normal = ground(walker)
    gate.row(walker:GetBlueprint().Physics.StandUpright and degrees(up(walker), { 0, 1, 0 }) < 0.01,
        'a walker stands upright on ' .. degrees(normal, { 0, 1, 0 }))
    gate.row(spread > 0 and math.abs(walker:GetPosition()[2] - (height - spread / 4)) < 0.001,
        'and lower by a quarter of ' .. spread)
    height, normal = ground(floater)
    local floats = floater:GetBlueprint().Physics.Elevation
    gate.row(floats > 0 and math.abs(floater:GetPosition()[2] - height - floats) < 0.001
        and degrees(up(floater), normal) < 0.2, 'a hovering tank floats ' .. floats .. ' above the slope and lies along it')
    local q = level:GetOrientation()
    gate.row(q[1] == 0 and q[3] == 0 and level:GetPosition()[2] == GetTerrainHeight(fx, fz), 'on level ground nothing tilts')

    -- On the way it lies on the ground it is on, and looks where it goes.
    IssueMove({ tank }, { hx, 0, hz + 4 })
    local worst, steps, before = 0, 0, tank:GetPosition()
    before = { before[1], before[2], before[3] }
    for _ = 1, 100 do
        WaitTicks(1)
        local _, n = ground(tank)
        worst = math.max(worst, degrees(up(tank), n))
        local now = tank:GetPosition()
        if now[1] ~= before[1] or now[3] ~= before[3] then steps = steps + 1 end
        before = { now[1], now[2], now[3] }
        if steps > 0 and tank:IsIdleState() then break end
    end
    gate.row(steps > 5 and worst < 0.2, 'all the way, ' .. steps .. ' steps: off by at most ' .. worst)

    local fx1, _, fz1 = turned(tank:GetOrientation(), 0, 0, 1)
    gate.row(math.abs(math.mod(tank:GetHeading() - math.atan2(fx1, fz1) + 3 * math.pi, 2 * math.pi) - math.pi) < 0.001,
        'its script hears where it looks: ' .. tank:GetHeading())

    -- Muzzle and turret go with the body.
    local bone = tank:GetBlueprint().Weapon[1].RackBones[1].MuzzleBones[1]
    local at, muzzle = tank:GetPosition(), tank:GetPosition(bone)
    local u = up(tank)
    local dx, dy, dz = muzzle[1] - at[1], muzzle[2] - at[2], muzzle[3] - at[3]
    local rest = level:GetPosition(bone)[2] - level:GetPosition()[2]
    gate.row(math.abs(dx * u[1] + dy * u[2] + dz * u[3] - rest) < 0.05,
        'its muzzle is as high above the slope as another one above level ground: ' .. rest)
    -- The ground under one that stands still.
    local p = level:GetPosition()
    FlattenMapRect(math.floor(p[1]) - 4, math.floor(p[3]) - 4, 8, 8, p[2] + 1)
    WaitTicks(2)
    gate.row(math.abs(level:GetPosition()[2] - GetTerrainHeight(p[1], p[3])) < 0.001, 'and it goes with ground that is raised')
    gate.done()
end)
