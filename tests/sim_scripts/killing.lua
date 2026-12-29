-- Unit::Kill (exe 0x006aeb20). It asks the script, CheckCanBeKilled, and leaves alone what may
-- not be killed, but for a commander off the ground that is played on. The unit cap forgets the
-- dead at once, SetDead comes before OnKilled, and less than half a unit is overkilled tenfold:
-- it leaves no wreck.
gate.want = 9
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
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(64)
    WaitTicks(20)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 69, z + 69)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(id, dx, dz)
        return CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- What OnKilled is told. `quiet`: and nothing happens then.
    local function hear(unit, quiet)
        local heard, shipped = { n = 0 }, unit.OnKilled
        unit.OnKilled = function(self, by, kind, ratio)
            heard.n, heard.dead, heard.ratio = heard.n + 1, self.Dead, ratio
            if not quiet then return shipped(self, by, kind, ratio) end
        end
        return heard
    end

    local tank = place('uel0201', 10, 10)
    WaitTicks(3)
    local heard = hear(tank)
    tank:SetCanBeKilled(false)
    local cost = GetArmyUnitCostTotal(1)
    tank:Kill()
    gate.row(heard.n == 0 and not tank:IsDead() and GetArmyUnitCostTotal(1) == cost, 'one that cannot be killed hears nothing of it')
    local fx, _, fz = unpack(tank:GetPosition())
    IssueMove({ tank }, { x + 30, 0, z + 10 })
    WaitTicks(50)
    local way = VDist2(tank:GetPosition()[1], tank:GetPosition()[3], fx, fz)
    gate.row(way > 5, 'and drives on: ' .. way)
    tank:SetCanBeKilled(true)
    cost = GetArmyUnitCostTotal(1)
    tank:Kill()
    gate.row(heard.n == 1 and tank:IsDead(), 'when it can be it is')
    gate.row(heard.dead == true, 'its script knows before OnKilled that it is dead')
    gate.row(not tank:BeenDestroyed() and GetArmyUnitCostTotal(1) < cost, 'it is still there, but the unit cap has forgotten it')

    -- A builder brings one up to `share`, and it is killed.
    local function unfinished(share, dz)
        local builder = place('uel0105', 40, dz)
        WaitTicks(3)
        IssueBuildMobile({ builder }, { x + 46.5, 0, z + dz + 0.5 }, 'ueb1101', {})
        for _ = 1, 600 do
            if builder.UnitBeingBuilt and builder.UnitBeingBuilt:GetFractionComplete() >= share then break end
            WaitTicks(1)
        end
        local target = builder.UnitBeingBuilt
        local told, at = hear(target), target:GetFractionComplete()
        target:Kill()
        builder:Destroy()
        return told, at
    end
    local told, at = unfinished(0.2, 20)
    gate.row(at < 0.5 and told.ratio == 10, at .. ' of a power generator is killed ' .. told.ratio .. ' times over')
    told, at = unfinished(0.6, 40)
    gate.row(at > 0.5 and told.ratio < 1, at .. ' of one is not: ' .. told.ratio)

    local acu = place('uel0001', 10, 50)
    WaitTicks(3)
    heard = hear(acu, true)
    acu:SetCanBeKilled(false)
    acu:Kill()
    gate.row(heard.n == 0, 'a commander can be protected too')
    SetPlayableRect(x + 30, z, x + 64, z + 64)
    acu:Kill()
    gate.row(heard.n == 1, 'but not off the ground that is played on')
    acu:Destroy()
    SetPlayableRect(0, 0, ScenarioInfo.size[1], ScenarioInfo.size[2])
    gate.done()
end)
