-- How near a builder has to be. Retail counts from the edge of what is worked on:
-- MaxBuildDistance to build, assist, repair and reclaim (twice that to go on repairing or
-- assisting), 5 to begin a capture.
gate.want = 14
gate.ticks = 6000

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
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 65, z + 65)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    local function rich()
        commander:SetProductionPerSecondEnergy(5000)
        commander:SetProductionPerSecondMass(500)
        commander:SetProductionActive(true)
    end
    WaitTicks(60)
    rich()

    local function foot(bp)
        local f = bp.Footprint or {}
        local sx, sz = f.SizeX or 0, f.SizeZ or 0
        return math.max(sx > 0 and sx or math.ceil(bp.SizeX or 1), sz > 0 and sz or math.ceil(bp.SizeZ or 1))
    end
    local function skirt(bp) return math.max(bp.Physics.SkirtSizeX or 0, bp.Physics.SkirtSizeZ or 0) end
    -- What is left between a builder and its work.
    local function gap(unit, p, size)
        local q = unit:GetPosition()
        return VDist2(q[1], q[3], p[1], p[3]) - foot(unit:GetBlueprint()) - size
    end
    local function reach(unit) return unit:GetBlueprint().Economy.MaxBuildDistance or 5 end
    local function rate(target, ticks)
        local before = target:GetFractionComplete()
        WaitTicks(ticks)
        return (target:GetFractionComplete() - before) / ticks
    end

    -- Somebody told to help from the other side of the field.
    local fac = __blueprints.ueb0101
    local acu = place('uel0001', 'ARMY_1', 5, 10)
    local helper = place('uel0105', 'ARMY_1', 42, 38)
    WaitTicks(5)
    local from = acu:GetPosition()
    from = { from[1], from[2], from[3] }
    IssueBuildMobile({ acu }, { x + 20, 0, z + 10 }, 'ueb0101', {})
    for _ = 1, 40 do
        if acu.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local built = acu.UnitBeingBuilt
    local at = acu:GetPosition()
    gate.row(built and VDist2(at[1], at[3], from[1], from[3]) < 0.5 and gap(acu, built:GetPosition(), skirt(fac)) <= reach(acu),
        'the commander reaches a factory ' .. VDist2(from[1], from[3], x + 20, z + 10) .. ' away from where it stands')
    WaitTicks(5)
    local alone = rate(built, 10)
    IssueGuard({ helper }, acu)
    WaitTicks(2)
    local far = rate(built, 10)
    gate.row(alone > 0 and math.abs(far - alone) < alone * 0.02 and gap(helper, built:GetPosition(), skirt(fac)) > reach(helper),
        'a helper across the field adds nothing: ' .. far .. ' a tick, ' .. alone .. ' without it')
    local seen
    for _ = 1, 300 do
        WaitTicks(1)
        if helper:IsUnitState('Building') then seen = true break end
    end
    local left = gap(helper, built:GetPosition(), skirt(fac))
    gate.row(seen and left <= reach(helper),
        'it walks up and begins ' .. left .. ' from the skirt, its reach is ' .. reach(helper))
    WaitTicks(3)
    local both = rate(built, 10)
    local want = alone * (acu:GetBuildRate() + helper:GetBuildRate()) / acu:GetBuildRate()
    gate.row(math.abs(both - want) < want * 0.02, 'and then adds its own rate: ' .. both .. ', expected ' .. want)
    local stood = helper:GetPosition()
    stood = { stood[1], stood[2], stood[3] }
    for _ = 1, 1500 do
        if built:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    WaitTicks(10)

    -- A factory with helpers at its side.
    local crew = { helper, place('uel0105', 'ARMY_1', 20, 20), place('uel0105', 'ARMY_1', 28, 10) }
    IssueClearCommands(crew)
    IssueClearCommands({ acu })
    local function make(guards)
        if guards then IssueGuard(guards, built) end
        IssueBuildFactory({ built }, 'uel0201', 1)
        for _ = 1, 100 do
            if built.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        WaitTicks(60)
        local tank = built.UnitBeingBuilt
        local speed = tank and rate(tank, 5) or 0
        for _ = 1, 600 do
            if not built.UnitBeingBuilt and table.getn(built:GetCommandQueue()) == 0 then break end
            WaitTicks(1)
        end
        WaitTicks(20)
        return speed
    end
    built:SetBuildRate(2)
    local own = make()
    local helped = make(crew)
    local more = own * (2 + 3 * helper:GetBuildRate()) / 2
    gate.row(own > 0 and math.abs(helped - more) < more * 0.02,
        'three helpers at a factory: ' .. helped .. ' a tick, ' .. own .. ' alone, expected ' .. more)

    -- Repair of something big.
    IssueClearCommands(crew)
    WaitTicks(2)
    built:SetHealth(nil, built:GetMaxHealth() * 0.9)
    local fixer = place('uel0105', 'ARMY_1', 58, 40)
    WaitTicks(3)
    IssueRepair({ fixer }, built)
    local begun
    for _ = 1, 400 do
        WaitTicks(1)
        if fixer:IsUnitState('Repairing') then begun = gap(fixer, built:GetPosition(), skirt(fac)) break end
    end
    gate.row(begun and begun <= reach(fixer), 'a repair begins ' .. tostring(begun) .. ' from the skirt')
    local hurt = built:GetHealth()
    WaitTicks(30)
    gate.row(built:GetHealth() > hurt, 'and mends it: ' .. hurt .. ' -> ' .. built:GetHealth())

    -- A reclaimer uses its own reach.
    IssueClearCommands({ fixer })
    local wreck
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            wreck = prop:GetBlueprint().BlueprintId
            break
        end
    end
    local rock = CreatePropHPR(wreck, x + 5, GetSurfaceHeight(x + 5, z + 50), z + 50, 0, 0, 0)
    rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 400, 0, 10 -- FAF's names
    rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 400, 0, 10 -- and vanilla's
    IssueClearCommands({ acu })
    IssueReclaim({ acu }, rock)
    begun = nil
    for _ = 1, 400 do
        WaitTicks(1)
        if acu:IsUnitState('Reclaiming') then begun = gap(acu, rock:GetPosition(), foot(rock:GetBlueprint())) break end
    end
    gate.row(begun and begun <= reach(acu),
        'a reclaim begins ' .. tostring(begun) .. ' from the rock, the commander reaches ' .. reach(acu))
    IssueClearCommands({ acu })

    -- Capture.
    local prize = place('ueb0101', 'ARMY_2', 45, 45)
    local thief = place('uel0105', 'ARMY_1', 20, 45)
    prize:SetCanTakeDamage(false)
    WaitTicks(3)
    IssueCapture({ thief }, prize)
    begun = nil
    for _ = 1, 400 do
        WaitTicks(1)
        if thief:IsUnitState('Capturing') then begun = gap(thief, prize:GetPosition(), foot(fac)) break end
    end
    gate.row(begun and begun <= 5, 'a capture begins ' .. tostring(begun) .. ' from the building')
    IssueClearCommands({ thief })
    WaitTicks(3)

    -- A station cannot walk: it helps what it can reach and nothing else.
    local hive = place('xrb0104', 'ARMY_1', 5, 35)
    WaitTicks(3)
    local function assisted(dx)
        local worker = place('uel0105', 'ARMY_1', dx, 30)
        WaitTicks(3)
        IssueBuildMobile({ worker }, { x + dx, 0, z + 35 }, 'ueb1101', {})
        for _ = 1, 60 do
            if worker.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local thing = worker.UnitBeingBuilt
        IssueGuard({ hive }, worker)
        WaitTicks(5)
        -- It cannot put that up itself, so its help is a repair.
        local helps, room = hive:IsUnitState('Repairing'), gap(hive, thing:GetPosition(), skirt(thing:GetBlueprint()))
        IssueClearCommands({ hive })
        worker:Destroy()
        thing:Destroy()
        WaitTicks(5)
        return helps, room
    end
    local helps, room = assisted(18)
    gate.row(helps and room <= reach(hive), 'a station helps ' .. room .. ' away, its reach is ' .. reach(hive))
    helps, room = assisted(32)
    gate.row(not helps and room > reach(hive), 'and not ' .. room .. ' away')

    -- Work that moves off: on up to twice the reach, then it is let go.
    local patient = place('uel0301', 'ARMY_1', 20, 55)
    patient:SetHealth(nil, patient:GetMaxHealth() * 0.2)
    local medic = place('uel0105', 'ARMY_1', 16, 55)
    WaitTicks(3)
    IssueRepair({ medic }, patient)
    WaitTicks(10)
    local busy = medic:IsUnitState('Repairing')
    local spot = medic:GetPosition()
    local bp = medic:GetBlueprint()
    Warp(patient, { spot[1] + reach(medic) * 1.6 + foot(bp), spot[2], spot[3] })
    WaitTicks(3)
    gate.row(busy and medic:IsUnitState('Repairing'), 'a repair goes on ' .. gap(medic, patient:GetPosition(), 0) .. ' away')
    Warp(patient, { spot[1] + reach(medic) * 2.4 + foot(bp), spot[2], spot[3] })
    WaitTicks(3)
    gate.row(busy and not medic:IsUnitState('Repairing') and table.getn(medic:GetCommandQueue()) == 0,
        'and ends ' .. gap(medic, patient:GetPosition(), 0) .. ' away')
    gate.row(VDist2(stood[1], stood[3], built:GetPosition()[1], built:GetPosition()[3]) > skirt(fac) / 2,
        'the first helper stood outside the building')
    gate.done()
end)
