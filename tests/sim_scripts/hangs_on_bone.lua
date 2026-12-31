-- What a script hangs on a bone is there: it has the whole transform of the bone, and its
-- offset is in that frame (Entity::CalculateAttachedTransform, exe 0x00680ab0). So the gate's
-- light, a sonar's or a missile defence's sphere, and the factories that FAF hangs behind its
-- ships. Bone -1 is the middle of the body, half of SizeY up, and -2 its origin (0x006b1050).
-- Bone 0 lies on its side in a quarter of the game's models.
gate.want = 12
gate.ticks = 3000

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
            if good and not (GetUnitsInRect(Rect(x, z, x + size, z + size)) or {})[1] then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(64)
    WaitTicks(60)
    local Entity = import('/lua/sim/entity.lua').Entity
    local ship = CreateUnitHPR('uel0401', 'ARMY_1', x + 20, GetSurfaceHeight(x + 20, z + 20), z + 20, 0, math.pi / 3, 0)
    WaitTicks(5)
    -- The bone that is the furthest from its middle.
    local bone, reach = 0, 0
    local function off(a, b) return VDist3(a, b) end
    for i = 0, ship:GetBoneCount() - 1 do
        local far = off(ship:GetPosition(i), ship:GetPosition())
        if far > reach then bone, reach = i, far end
    end
    local thing = Entity()
    thing:AttachTo(ship, bone)
    WaitTicks(3)
    gate.row(reach > 2 and off(thing:GetPosition(), ship:GetPosition(bone)) < 0.01,
        'on a bone ' .. reach .. ' from the middle it is ' .. off(thing:GetPosition(), ship:GetPosition(bone)) .. ' from the bone')

    -- What hangs on something younger that drives has its turn after that, and is not a tick behind.
    local tag = Entity()
    local cart = CreateUnitHPR('uel0201', 'ARMY_1', x + 4, GetSurfaceHeight(x + 4, z + 4), z + 4, 0, 0, 0)
    tag:AttachTo(cart, 0)
    IssueMove({ cart }, Vector(x + 4, 0, z + 60))
    WaitTicks(20)
    local lag, way = 0, 0
    for _ = 1, 20 do
        local was = { unpack(cart:GetPosition()) }
        WaitTicks(1)
        way = way + off(was, cart:GetPosition())
        lag = math.max(lag, off(tag:GetPosition(), cart:GetPosition(0)))
    end
    gate.row(way > 2 and lag < 0.01, 'on a tank that is younger and drove ' .. way .. ' it was never more than ' .. lag .. ' from its bone')
    tag:Destroy()
    cart:Destroy()

    -- The gate's bones lie on their side, and it does not move.
    local hall = CreateUnitHPR('ueb0304', 'ARMY_1', x + 44, GetSurfaceHeight(x + 44, z + 20), z + 20, 0, math.pi / 3, 0)
    WaitTicks(5)
    local h, half = hall:GetHeading(), hall:GetBlueprint().SizeY / 2
    local p = { unpack(hall:GetPosition()) } -- its table goes with it
    local function before(up, ahead) return { p[1] + ahead * math.sin(h), p[2] + up, p[3] + ahead * math.cos(h) } end
    local function hang(what, on, offset)
        what:AttachBoneTo(-1, hall, on)
        if offset then what:SetParentOffset(offset) end
        WaitTicks(3)
        return what:GetPosition()
    end
    local light = Entity()
    local gap = off(hang(light, -1, Vector(0, 2, 3)), before(half + 2, 3))
    gate.row(half > 0 and gap < 0.01, 'on -1 it is ' .. gap .. ' from three before the middle of the body and two up')
    local a, b = light:GetOrientation(), hall:GetOrientation()
    local turned = math.abs(a[1] * b[1] + a[2] * b[2] + a[3] * b[3] + a[4] * b[4])
    gate.row(turned > 0.9999, 'and faces where the unit faces: ' .. turned)
    gap = off(hang(light, -1), before(half, 0))
    gate.row(gap < 0.01, 'hung there anew it has no offset: ' .. gap)
    gap = off(hang(light, -2, Vector(0, 2, 3)), before(2, 3))
    gate.row(gap < 0.01, 'on -2 it is ' .. gap .. ' from there, but from the origin')
    local dx, dy, dz = hall:GetBoneDirection(0)
    local root = hall:GetPosition(0)
    local due = { root[1] + 3 * dx, root[2] + 3 * dy, root[3] + 3 * dz }
    gap = off(hang(light, 0, Vector(0, 0, 3)), due)
    gate.row(gap < 0.01, 'on bone 0 three along the bone, which points ' .. dy .. ' up: ' .. gap .. ' off')
    -- A unit too: so the Tempest's script moves what it builds off the pad.
    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x + 44, GetSurfaceHeight(x + 44, z + 40), z + 40, 0, 0, 0)
    WaitTicks(2)
    tank:AttachBoneTo(-2, hall, 0)
    tank:SetParentOffset(Vector(0, 0, 3))
    WaitTicks(3)
    gap = off(tank:GetPosition(), due)
    gate.row(gap < 0.01, 'and a unit: ' .. gap .. ' off')
    tank:AttachBoneTo(-2, hall, -1)
    WaitTicks(3)
    gap = off(tank:GetPosition(), before(half, 0))
    gate.row(gap < 0.01, 'and in the middle of the body: ' .. gap .. ' off')
    tank:Destroy()
    -- On what has no body and no bones it is where that is, as FAF's factories hang.
    local next = Entity()
    next:AttachTo(light, -1)
    WaitTicks(3)
    gap = off(next:GetPosition(), light:GetPosition())
    gate.row(gap < 0.01, 'on a thing without a body it is ' .. gap .. ' from that')

    -- On the way it stays there, but for what the unit covers in a tick.
    IssueMove({ ship }, { x + 50, GetSurfaceHeight(x + 50, z + 50), z + 50 })
    local worst, went = 0, 0
    local start = { unpack(ship:GetPosition()) }
    local last = start
    for _ = 1, 80 do
        WaitTicks(1)
        local now = ship:GetPosition()
        went = math.max(went, off(now, last))
        last = { now[1], now[2], now[3] }
        worst = math.max(worst, off(thing:GetPosition(), ship:GetPosition(bone)))
    end
    gate.row(off(last, start) > 2, 'it drives ' .. off(last, start))
    -- A turn moves the bone further than the middle.
    gate.row(went > 0 and worst < 3 * went, 'and is never more than ' .. worst .. ' from its bone, a tick is ' .. went)
    gate.done()
end)
