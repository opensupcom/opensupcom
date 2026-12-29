-- What a script tells the engine about a unit or a weapon has its effect: the layers a weapon
-- may fire at, a unit that is no target, a unit that nobody may reclaim.
gate.want = 9
gate.ticks = 3000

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
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local tower = place('ueb2101', 'ARMY_1', 32, 20)
    local gun = tower:GetWeapon(1)
    local interval = math.max(1, math.ceil(gun:GetBlueprint().TargetCheckInterval * 10 - 0.001))
    local function look() WaitTicks(interval + 3) return gun:GetCurrentTarget() end
    local tank = place('uel0201', 'ARMY_2', 32, 34)
    tank:SetCanTakeDamage(false)
    tank:SetImmobile(true)
    tank:SetFireState(1)
    WaitTicks(table.getn(ListArmies()) + 1)
    gate.row(look() == tank, 'a tower has a tank in range for its target')
    gun:SetFireTargetLayerCaps('Air|Sub')
    gate.row(look() == nil, 'not when it may fire at the air and under water only')
    gun:SetFireTargetLayerCaps('Land|Water')
    gate.row(look() == tank, 'land again: the tank')
    gun:SetFireTargetLayerCaps('None')
    gate.row(look() == nil, 'none: nothing')
    gun:SetFireTargetLayerCaps('Land')
    gate.row(look() == tank, 'land again: the tank')
    tank:SetDoNotTarget(true)
    gate.row(look() == nil, 'a unit that is not to be a target is none')
    tank:SetDoNotTarget(false)
    gate.row(look() == tank, 'and is one again')

    local engineer = place('uel0105', 'ARMY_1', 10, 40)
    local old = place('uel0201', 'ARMY_1', 14, 40)
    old:SetReclaimable(false)
    IssueReclaim({ engineer }, old)
    WaitTicks(100)
    gate.row(not old:IsDead() and old:GetFractionComplete() == 1 and old:GetHealth() == old:GetMaxHealth(),
        'a unit that may not be reclaimed stays whole')
    IssueClearCommands({ engineer })
    old:SetReclaimable(true)
    IssueReclaim({ engineer }, old)
    for _ = 1, 600 do
        if old:BeenDestroyed() then break end
        WaitTicks(1)
    end
    gate.row(old:BeenDestroyed(), 'one that may is taken apart')
    gate.done()
end)
