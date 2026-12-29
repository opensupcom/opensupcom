-- Bodies that come to rest inside each other move apart. A body looks for contacts while it
-- moves at all, order or no order, so one that was pushed into its neighbour after it had
-- arrived notices where it stops; and so does one that was put there.
gate.want = 4
gate.ticks = 3000

-- A w by d patch of open water at least four deep, or of level dry ground.
local function site(w, d, water)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 4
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
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function distance(a, b)
    local p, q = a:GetPosition(), b:GetPosition()
    return VDist2(p[1], p[3], q[1], q[3])
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(80, 200, true)
    local ships = {}
    for i = 0, 7 do
        ships[i + 1] = place('ues0202', x + 28 + 8 * math.mod(i, 4), z + 8 + 8 * math.floor(i / 4))
    end
    local goal = { x + 40, GetSurfaceHeight(x + 40, z + 180), z + 180 }
    for _, ship in ships do IssueMove({ ship }, goal) end
    local waited, under_way = 0, 0
    repeat
        WaitTicks(11)
        waited = waited + 10
        under_way = 0
        for _, ship in ships do under_way = under_way + table.getn(ship:GetCommandQueue()) end
    until under_way == 0 or waited > 1600
    WaitTicks(300)
    local resting, closest = 0, 1e9
    for i, a in ships do
        if a:IsIdleState() then resting = resting + 1 end
        for j = i + 1, 8 do closest = math.min(closest, distance(a, ships[j])) end
    end
    local beam = ships[1]:GetBlueprint().SizeX
    gate.row(resting == 8, resting .. ' of 8 cruisers at rest, orders done after ' .. waited .. ' ticks')
    gate.row(closest > beam, 'the closest two lie ' .. closest .. ' apart, their beam is ' .. beam)

    x, z = site(40, 40, false)
    local a, b = place('uel0201', x + 20, z + 20), place('uel0201', x + 30, z + 20)
    WaitTicks(30)
    local apart = distance(a, b)
    Warp(b, { x + 20.2, GetSurfaceHeight(x + 20.2, z + 20), z + 20 })
    WaitTicks(60)
    local width = a:GetBlueprint().SizeX
    gate.row(apart > 5 and distance(a, b) > width,
        'a tank warped into another ends ' .. distance(a, b) .. ' from it, their width is ' .. width)
    local p = a:GetPosition()
    local still = { p[1], p[3] }
    WaitTicks(30)
    p = a:GetPosition()
    gate.row(VDist2(p[1], p[3], still[1], still[2]) < 0.001, 'and both have come to rest again')
    gate.done()
end)
