-- A teleport is the script's work. The order gives it the place to go to and lasts until it is
-- done: the script charges for energy over time, then warps.
gate.want = 11
gate.ticks = 4000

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
    local x, z = site(60)
    local acu = CreateUnitHPR('uel0001', 'ARMY_1', x + 5, GetSurfaceHeight(x + 5, z + 5), z + 5, 0, 1, 0)
    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x + 5, GetSurfaceHeight(x + 5, z + 12), z + 12, 0, 0, 0)
    acu:AddCommandCap('RULEUCC_Teleport')
    acu:SetProductionPerSecondEnergy(20000) -- more than any teleport draws
    acu:SetProductionActive(true)
    WaitTicks(60)
    IssueClearCommands({ acu })
    WaitTicks(2)

    -- What the script hears, asks for, and tells the panel.
    local heard, asked, failed, progress = nil, nil, 0, {}
    local began = acu.OnTeleportUnit
    acu.OnTeleportUnit = function(self, teleporter, location, orientation)
        heard = { teleporter, location, orientation }
        return began(self, teleporter, location, orientation)
    end
    local shipped_failed = acu.OnFailedTeleport
    acu.OnFailedTeleport = function(self)
        failed = failed + 1
        return shipped_failed(self)
    end
    local shipped_progress = acu.SetWorkProgress
    acu.SetWorkProgress = function(self, value)
        table.insert(progress, value)
        return shipped_progress(self, value)
    end
    local create = CreateEconomyEvent
    CreateEconomyEvent = function(unit, energy, mass, time, callback)
        if unit == acu then asked = { energy, time } end
        return create(unit, energy, mass, time, callback)
    end

    local function at(px, pz)
        local p = acu:GetPosition()
        return VDist2(p[1], p[3], px, pz)
    end
    local tx, tz = x + 45, z + 40
    local from = acu:GetPosition()
    local start, wanted, spent = GetGameTick(), 0, 0
    IssueTeleport({ acu }, { tx, 0, tz })
    IssueMove({ acu }, { tx, 0, tz + 10 })
    WaitTicks(3)
    gate.row(heard and heard[1] == acu and VDist2(heard[2][1], heard[2][3], tx, tz) < 1.5 and table.getn(heard[3]) == 4,
        'the script was told ' .. (heard and heard[2] and heard[2][1] .. ', ' .. heard[2][3] or 'nothing') .. ' of ' .. tx .. ', ' .. tz)
    gate.row(asked and acu:IsUnitState('Teleporting') and VDist2(from[1], from[3], acu:GetPosition()[1], acu:GetPosition()[3]) < 0.1,
        'it charges and the unit still stands where it was')
    local arrived
    for _ = 1, 1000 do
        wanted = brain:GetEconomyRequested('ENERGY')
        if at(tx, tz) < 2 then arrived = GetGameTick() break end
        spent = spent + brain:GetEconomyUsage('ENERGY')
        WaitTicks(1)
    end
    gate.row(arrived and asked and arrived - start >= asked[2] * 10 and arrived - start <= asked[2] * 10 + 8,
        'it arrived after ' .. tostring(arrived and arrived - start) .. ' ticks, its script asked for ' .. tostring(asked and asked[2] * 10))
    gate.row(asked and spent > asked[1] * 0.9 and spent < asked[1] * 1.1,
        'and paid ' .. spent .. ' energy of ' .. tostring(asked and asked[1]))
    local n = table.getn(progress)
    gate.row(asked and n > asked[2] * 9 and progress[math.floor(n / 2)] > 0.3 and progress[math.floor(n / 2)] < 0.7,
        'its progress was shown ' .. n .. ' times')
    WaitTicks(2)
    local p = acu:GetPosition()
    gate.row(math.abs(p[2] - GetSurfaceHeight(p[1], p[3])) < 0.5, 'it stands on the ground, at ' .. p[2])
    WaitTicks(60)
    gate.row(not acu:IsUnitState('Teleporting') and failed == 0 and at(tx, tz + 10) < 3,
        'then it walked on to its next order, ' .. at(tx, tz + 10) .. ' away')

    -- Taken away half way.
    asked = nil
    IssueClearCommands({ acu })
    from = acu:GetPosition()
    IssueTeleport({ acu }, { x + 5, 0, z + 5 })
    WaitTicks(10)
    local charging = asked and brain:GetEconomyRequested('ENERGY')
    IssueClearCommands({ acu })
    WaitTicks(3)
    gate.row(charging and charging > 1 and failed == 1 and brain:GetEconomyRequested('ENERGY') < charging / 2,
        'stopped, the script was told ' .. failed .. ' times and pays no more')
    WaitTicks(200)
    gate.row(at(from[1], from[3]) < 1, 'and it stayed where it was')

    -- A place where something stands is not where it lands.
    local builder = CreateUnitHPR('uel0105', 'ARMY_1', x + 24, GetSurfaceHeight(x + 24, z + 20), z + 20, 0, 0, 0)
    builder:SetBuildRate(100)
    WaitTicks(3)
    IssueBuildMobile({ builder }, { x + 20, 0, z + 20 }, 'ueb1101', {})
    local hut
    for _ = 1, 100 do
        hut = hut or builder.UnitBeingBuilt
        if hut and hut:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    WaitTicks(5)
    local h = hut:GetPosition()
    IssueTeleport({ acu }, { h[1], 0, h[3] })
    WaitTicks(400)
    gate.row(at(h[1], h[3]) > 1 and at(h[1], h[3]) < 10,
        'sent onto a building it landed ' .. at(h[1], h[3]) .. ' from its middle')
    -- Off the map there is nowhere to go: such an order is not taken (exe
    -- 0x006f6460), so the script is not asked and has nothing to call failed.
    failed = 0
    IssueTeleport({ acu }, { -50, 0, 20 })
    WaitTicks(5)
    gate.row(failed == 0 and not acu:IsUnitState('Teleporting') and table.getn(acu:GetCommandQueue()) == 0 and at(h[1], h[3]) < 10,
        'sent off the map it stays, with ' .. table.getn(acu:GetCommandQueue()) .. ' orders')
    CreateEconomyEvent = create
    gate.done()
end)
