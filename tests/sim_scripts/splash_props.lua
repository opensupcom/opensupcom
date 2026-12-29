-- An area of damage reaches trees, rocks and wrecks. The grid of what can be hit is asked with
-- the flags of units, props and the rest (0xf00); a shot asks without the props (0xd00, exe
-- 0x00503d00, 0x006a434e) and flies through them, as landed_aircraft.lua shows. When it comes
-- down it does reach them.
gate.want = 15
gate.ticks = 6000

local function site(size)
    for z = 60, 960 - size, 10 do
        for x = 60, 960 - size, 10 do
            local good, first = true, GetTerrainHeight(x, z)
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local h = GetTerrainHeight(x + dx, z + dz)
                    good = math.abs(h - first) < 1.5 and h > GetSurfaceHeight(x + dx, z + dz) - 0.01
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

-- The first blueprint of a kind, by name; without a class any will do.
local function prop_like(folder, class)
    local kind
    for id, bp in __blueprints do
        if type(id) == 'string' and string.find(id, folder, 1, true) and (not class or bp.ScriptClass == class) and (bp.SizeX or 0) > 0
            and not (kind and kind < id) then
            kind = id
        end
    end
    return kind or error('no prop like ' .. folder)
end

ForkThread(function()
    WaitTicks(1)
    local X, Z = site(70)
    for _, prop in GetReclaimablesInRect(Rect(X - 5, Z - 5, X + 75, Z + 75)) or {} do prop:Destroy() end
    WaitTicks(1)
    local function at(dx, dz) return { X + dx, GetSurfaceHeight(X + dx, Z + dz), Z + dz } end
    local function put(kind, dx, dz)
        local p = at(dx, dz)
        return CreatePropHPR(kind, p[1], p[2], p[3], 0, 0, 0)
    end
    local function wreck(dx, dz)
        local p = at(dx, dz)
        local tank = CreateUnitHPR('uel0201', 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
        tank:CreateWreckageProp(0)
        tank:Destroy()
        WaitTicks(1)
        for _, thing in GetReclaimablesInRect(Rect(p[1] - 1, p[3] - 1, p[1] + 1, p[3] + 1)) or {} do
            if thing.IsWreckage or string.find(string.lower(thing:GetBlueprint().BlueprintId or ''), 'wreck') then
                return thing
            end
        end
        error('no wreck')
    end
    local tree_kind = prop_like('/trees/', 'Tree')
    local group_kind = prop_like('/trees/groups/', 'TreeGroup')
    local rock_kind = prop_like('/rocks/')

    -- Four things round a place, each of which writes down what hits it and does
    -- nothing else about it.
    local function around(dx, dz, r)
        local things = { tree = put(tree_kind, dx + r, dz), group = put(group_kind, dx, dz - r),
                         rock = put(rock_kind, dx - r, dz), wreck = wreck(dx, dz + r) }
        local heard = {}
        for name, thing in things do
            local kinds = {}
            heard[name] = kinds
            thing.OnDamage = function(self, instigator, amount, direction, kind)
                kinds[kind] = true
            end
        end
        return heard
    end
    local function rows(heard, what, kind)
        for _, name in { 'tree', 'group', 'rock', 'wreck' } do
            gate.row(heard[name][kind], what .. ' reaches a ' .. name)
        end
    end

    local heard = around(10, 10, 3)
    DamageArea(nil, at(10, 10), 8, 5, 'Normal', true)
    rows(heard, 'an area of damage', 'Normal')
    heard = around(35, 10, 3)
    DamageRing(nil, at(35, 10), 0.1, 8, 5, 'Fire', true)
    rows(heard, 'a ring', 'Fire')

    -- What the script of a tree does then: it falls over. FAF has a kind of damage
    -- for trees alone, for what comes down beside them.
    local function upright(tree)
        local q = tree:GetOrientation()
        return math.abs(q[1]) + math.abs(q[3]) < 0.0001
    end
    local tree = put(tree_kind, 60, 10)
    DamageArea(nil, at(60, 10), 2, 1, 'Force', true)
    WaitTicks(3)
    gate.row(not upright(tree), 'a blow over an area fells a tree')
    local faf = CreateUnitHPR('uel0201', 'ARMY_1', X + 65, GetSurfaceHeight(X + 65, Z + 65), Z + 65, 0, 0, 0).Blueprint ~= nil
    tree = put(tree_kind, 60, 25)
    DamageArea(nil, at(60, 25), 2, 1, 'TreeForce', true)
    WaitTicks(3)
    gate.row(upright(tree) == not faf, "FAF's blow for trees does it too, vanilla knows none")

    -- A real shell that comes down among the four.
    local gun = CreateUnitHPR('uel0103', 'ARMY_1', X + 35, GetSurfaceHeight(X + 35, Z + 60), Z + 60, 0, 0, 0)
    local shot = gun:GetWeapon(1):GetBlueprint()
    heard = around(35, 40, shot.DamageRadius * 0.7)
    IssueAttack({ gun }, at(35, 40))
    for tick = 1, 900 do
        local kind = shot.DamageType
        if heard.tree[kind] and heard.group[kind] and heard.rock[kind] and heard.wreck[kind] then break end
        WaitTicks(1)
    end
    rows(heard, 'a shell that comes down beside it', shot.DamageType)
    local blown = false
    for _, kinds in heard do blown = blown or kinds.TreeForce or false end
    gate.row(blown == faf, "and FAF's blows trees over as well")
    gate.done()
end)
