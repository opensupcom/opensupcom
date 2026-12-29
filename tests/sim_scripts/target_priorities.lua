-- What a weapon takes by itself (exe 0x005de4e0, asked by the task at 0x005df7e0). The first of
-- its TargetPriorities that names a target decides, and what none of them names is never taken.
-- A turret then takes what lies nearest to where it points and any other gun what is nearest,
-- but the present target stays among equals. A target nobody has seen has no place in the list.
gate.want = 12
gate.ticks = 4000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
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
    local x, z = site(64)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 74, z + 74)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    gate.watch(x + 32, z + 32, 60)
    local function place(bp, army, dx, dz)
        local unit = CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        if army == 'ARMY_2' then unit:SetCanTakeDamage(false) end
        return unit
    end
    local function name(target) return target and target:GetUnitId() or 'none' end
    -- The armies look about in turn, one a tick: after a round what is new is known.
    local function round() WaitTicks(table.getn(ListArmies()) + 1) end

    -- A point defence looks along +z. The generator is near and straight ahead,
    -- the tank farther off and to the side.
    local tower = place('ueb2101', 'ARMY_1', 32, 20)
    local gun = tower:GetWeapon(1)
    local interval = math.max(1, math.ceil(gun:GetBlueprint().TargetCheckInterval * 10 - 0.001))
    local function look() WaitTicks(interval + 3) return gun:GetCurrentTarget() end
    local generator = place('ueb1101', 'ARMY_2', 32, 30)
    local tank = place('uel0201', 'ARMY_2', 48, 26)
    tank:SetImmobile(true)
    round()
    gun:SetTargetingPriorities({ categories.MOBILE, categories.STRUCTURE })
    local t = look()
    gate.row(t == tank, 'mobile first: the far tank, not the near generator: ' .. name(t))
    gun:SetTargetingPriorities({ categories.STRUCTURE, categories.MOBILE })
    t = look()
    gate.row(t == generator, 'structures first: the generator: ' .. name(t))
    gun:SetTargetingPriorities({ categories.AIR })
    gun:ResetTarget()
    t = look()
    gate.row(t == nil, 'aircraft only: nothing: ' .. name(t))
    -- FAF hands over one table for all weapons and empties it afterwards.
    local list = { categories.MOBILE }
    gun:SetTargetingPriorities(list)
    list[1] = nil
    t = look()
    gate.row(t == tank, 'the weapon keeps a list of its own: ' .. name(t))
    gate.row(not pcall(function() gun:SetTargetingPriorities(nil) end), 'a list that is none is an error')

    -- Among equals: the turret has the tank, and keeps it.
    gun:SetTargetingPriorities({ categories.ALLUNITS })
    t = look()
    gate.row(t == tank, 'among equals the present target stays: ' .. name(t))
    -- From rest it takes the one its barrel points nearest to, whatever lies
    -- closer. (FAF's script turns a new tower towards an enemy.) The first tower
    -- has seen them all before the second is there.
    generator:Destroy()
    generator = place('ueb1101', 'ARMY_2', 32, 36)
    local near = place('ueb1101', 'ARMY_2', 40, 18)
    WaitTicks(5)
    tower:Destroy()
    WaitTicks(2)
    tower = place('ueb2101', 'ARMY_1', 32, 20)
    gun = tower:GetWeapon(1)
    gun:SetTargetingPriorities({ categories.ALLUNITS })
    local ax, _, az = tower:GetBoneDirection(gun:GetBlueprint().RackBones[1].MuzzleBones[1])
    local ahead, most
    for _, other in { generator, near, tank } do
        local p, q = tower:GetPosition(), other:GetPosition()
        local dx, dz = q[1] - p[1], q[3] - p[3]
        local cos = (ax * dx + az * dz) / math.sqrt(dx * dx + dz * dz)
        if not most or cos > most then ahead, most = other, cos end
    end
    t = look()
    gate.row(t == ahead and t ~= near, 'a turret takes what it points at, not what is nearer beside it: '
        .. (t == near and 'the one beside it' or name(t)))
    near:Destroy()

    -- A dead target stays until the next look, and one look is an interval.
    local got, lost = 0, 0
    local shippedgot, shippedlost = gun.OnGotTarget, gun.OnLostTarget
    gun.OnGotTarget = function(self) got = got + 1 return shippedgot(self) end
    gun.OnLostTarget = function(self) lost = lost + 1 return shippedlost(self) end
    t:Destroy()
    local still = gun:GetCurrentTarget() == t -- until the tick is over (0x006dfe10)
    WaitTicks(1)
    gate.row(still and gun:GetCurrentTarget() ~= t, 'a target that is gone is no target')
    t = look()
    gate.row(t and got == 0 and lost == 0, 'from one target to the next the script hears nothing: ' .. name(t)
        .. ', got ' .. got .. ', lost ' .. lost)
    t:Destroy()
    look()
    gate.row(lost == 1, 'and with none left it hears so once: ' .. lost)

    -- The shipped lists, through the shipped script.
    local wall, scout = place('ueb5101', 'ARMY_2', 32, 27), place('uel0201', 'ARMY_2', 44, 30)
    scout:SetImmobile(true)
    gun:SetWeaponPriorities()
    round()
    t = look()
    gate.row(t == scout, 'the shipped list passes the wall for the tank behind it: ' .. name(t))
    if DiskGetFileInfo('/lua/WeaponPriorities.lua') then
        -- FAF's own interface: the player's choice, as the interface sends it.
        generator = place('ueb1101', 'ARMY_2', 32, 36)
        round()
        import('/lua/WeaponPriorities.lua').SetWeaponPriorities({ SelectedUnits = { tower:GetEntityId() },
            prioritiesTable = '{categories.STRUCTURE}', name = 'structures', exclusive = true, hideMsg = true })
        t = look()
        gate.row(t == generator, "FAF's interface puts structures first: " .. name(t))
    else
        gate.row(true, 'this game has no interface for it')
    end
    gate.done()
end)
