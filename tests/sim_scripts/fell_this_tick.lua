-- Destroy marks and queues, whatever it is called on (exe 0x00680580, FAF 0x00679af0). It goes
-- when the tick is over, after every script has had its turn (Moho 0x103194a7). Until then it
-- is there: what lists units by place or platoon lists it, and it answers. Only what searches
-- for units to use leaves it out.
gate.want = 28
gate.ticks = 600

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local x, z = brain:GetArmyStartPos()
    x, z = x + 30, z + 30
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(id, dx, dz, army)
        local p = spot(dx, dz)
        return CreateUnitHPR(id, army or 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function has(list, unit)
        for _, u in list or {} do if u == unit then return true end end
        return false
    end
    local function near(unit, r)
        local p = unit:GetPosition()
        return Rect(p[1] - r, p[3] - r, p[1] + r, p[3] + r)
    end
    -- What hears of its end, in order.
    local heard = {}
    local function listen(thing, name)
        local shipped = thing.OnDestroy
        thing.OnDestroy = function(self)
            table.insert(heard, name)
            shipped(self)
        end
    end

    -- Its own thread ends it, as DeathThread does, and its platoon's wakes up after it.
    local eng = place('uel0105', 0, 0)
    local platoon = brain:MakePlatoon('', '')
    brain:AssignUnitsToPlatoon(platoon, { eng }, 'Support', 'none')
    listen(eng, 'engineer')
    WaitTicks(3)
    local at = eng:GetPosition()
    local id = eng:GetEntityId()
    local r = {}
    eng:ForkThread(function(self)
        WaitTicks(5)
        self:Destroy()
        self:Destroy()
    end)
    ForkThread(function()
        WaitTicks(5)
        local units = platoon:GetPlatoonUnits()
        r.platoon = table.getn(units)
        r.place = units[1] and units[1]:GetPosition()
        r.squad = table.getn(platoon:GetSquadUnits('Support'))
        r.platoon_place = platoon:GetPlatoonPosition()
        r.counted = platoon:PlatoonCategoryCount(categories.ALLUNITS)
        r.been = eng:BeenDestroyed()
        r.by_id = GetEntityById(id) == eng
        r.rect = has(GetUnitsInRect(near(eng, 2)), eng)
        r.list = has(brain:GetListOfUnits(categories.uel0105, false, false), eng)
        r.around = has(brain:GetUnitsAroundPoint(categories.uel0105, at, 5, 'Ally'), eng)
        r.category = EntityCategoryContains(categories.ENGINEER, eng)
        r.told = table.getn(heard)
        IssueClearCommands({ eng })
        IssueMove({ eng }, spot(10, 10))
        r.orders = table.getn(eng:GetCommandQueue())
        r.fork = eng:ForkThread(function(self)
            WaitTicks(1)
            r.outlived = true
        end)
    end)
    WaitTicks(1)
    gate.row(table.getn(heard) == 0 and not eng:BeenDestroyed(), 'before that it is there')
    for _ = 1, 20 do if r.been == nil then WaitTicks(1) end end
    gate.row(r.been, 'in the tick it is destroyed, it has been destroyed')
    gate.row(r.platoon == 1 and r.squad == 1, 'its platoon still lists it, and its squad: ' .. r.platoon .. ', ' .. r.squad)
    gate.row(r.place and VDist3(r.place, at) < 1, 'and it still says where it is')
    gate.row(r.platoon_place and VDist2(r.platoon_place[1], r.platoon_place[3], at[1], at[3]) < 1, 'and so does the platoon')
    gate.row(r.by_id and r.rect, 'it is found by its number and in its rectangle')
    gate.row(r.category, 'and it still has its categories')
    gate.row(r.counted == 0 and not r.list and not r.around, 'nobody finds it to use it: ' .. tostring(r.counted) .. ', ' .. tostring(r.list) .. ', ' .. tostring(r.around))
    gate.row(r.orders == 1, 'an order goes into its queue: ' .. r.orders)
    gate.row(r.told == 0, 'its script has not heard of its end yet: ' .. r.told)
    gate.row(table.getn(heard) == 1, 'when the tick is over it has, once: ' .. table.getn(heard))
    gate.row(not brain:PlatoonExists(platoon) and GetEntityById(id) == nil and not has(GetUnitsInRect(Rect(at[1] - 2, at[3] - 2, at[1] + 2, at[3] + 2)), eng),
        'it is gone, and its platoon with it')
    gate.row(not pcall(eng.GetEntityId, eng) and eng:BeenDestroyed() and IsDestroyed(eng), 'and does not answer any more')
    WaitTicks(3)
    gate.row(not r.outlived, 'a thread it began in that tick ends with it')

    -- They go in the order they were destroyed in, and what an OnDestroy destroys goes in the same tick.
    heard = {}
    local a, b, c = place('uel0201', 0, 0), place('uel0201', 6, 0), place('uel0201', 12, 0)
    listen(a, 'a') listen(b, 'b') listen(c, 'c')
    local told = b.OnDestroy
    b.OnDestroy = function(self)
        told(self)
        a:Destroy()
    end
    WaitTicks(2)
    c:Destroy()
    b:Destroy()
    WaitTicks(1)
    gate.row(table.concat(heard, ' ') == 'c b a', 'they go in the order they were destroyed in: ' .. table.concat(heard, ' '))

    -- To destroy it is not to kill it: until it goes it can still die.
    local tank = place('uel0201', 0, 0)
    local killed = 0
    local shipped = tank.OnKilled
    tank.OnKilled = function(self, instigator, type, ratio)
        killed = killed + 1
        shipped(self, instigator, type, ratio)
    end
    WaitTicks(2)
    tank:Destroy()
    tank:Kill()
    tank:Kill()
    gate.row(killed == 1, 'one that is destroyed can still be killed, once: ' .. killed)

    -- The dead are not found to be used either, though they lie there for a while.
    local corpse = place('uel0201', 0, 8)
    WaitTicks(2)
    corpse:Kill()
    gate.row(not corpse:BeenDestroyed() and has(GetUnitsInRect(near(corpse, 2)), corpse)
        and not has(brain:GetListOfUnits(categories.uel0201, false, false), corpse)
        and not has(brain:GetUnitsAroundPoint(categories.uel0201, corpse:GetPosition(), 5, 'Ally'), corpse),
        'a dead one is in its rectangle, and in no list of units to use')

    -- Neighbours hear of it when it goes.
    local factory = place('ueb0101', 0, 24)
    local generator = place('ueb1101', 5, 24)
    WaitTicks(5)
    local gone
    local parted = factory.OnNotAdjacentTo
    factory.OnNotAdjacentTo = function(self, other)
        gone = other == generator and other:BeenDestroyed() and other:GetEntityId() ~= nil
        return parted(self, other)
    end
    generator:Destroy()
    local at_once = gone
    WaitTicks(1)
    gate.row(at_once == nil and gone, 'a neighbour hears of it when it goes, and can still ask it')

    -- What works on it lets go.
    local mason, wall = place('uel0105', 0, 40), place('ueb1101', 4, 40)
    WaitTicks(2)
    wall:SetHealth(wall, 5)
    local stopped
    local over = mason.OnStopBuild
    mason.OnStopBuild = function(self, built, order)
        stopped = built == wall and pcall(built.GetEntityId, built)
        return over(self, built, order)
    end
    IssueRepair({ mason }, wall)
    for _ = 1, 60 do if not mason:IsUnitState('Repairing') then WaitTicks(1) end end
    local at_work = mason:IsUnitState('Repairing')
    wall:Destroy()
    WaitTicks(1)
    gate.row(at_work and stopped and not mason:IsUnitState('Repairing'), 'who repaired it has stopped, and was told of what')

    -- A rock is no different.
    local rock = CreateProp(spot(20, 0), '/env/evergreen/props/rocks/Rock01_prop.bp')
    heard = {}
    listen(rock, 'rock')
    WaitTicks(1)
    local where = near(rock, 2)
    rock:Destroy()
    gate.row(rock:BeenDestroyed() and table.getn(heard) == 0 and has(GetReclaimablesInRect(where), rock), 'a rock is there until the tick is over')
    WaitTicks(1)
    gate.row(table.getn(heard) == 1 and not has(GetReclaimablesInRect(where), rock), 'and then it is not')

    -- Nor is one that changes hands: the old one goes like any other.
    local mine = place('uel0201', 20, 8)
    listen(mine, 'mine')
    heard = {}
    WaitTicks(2)
    local lost = brain:GetArmyStat('Units_Killed', 0).Value
    local theirs = ChangeUnitArmy(mine, 2)
    gate.row(theirs and theirs ~= mine and mine:BeenDestroyed() and table.getn(heard) == 0, 'one that changes hands is there until the tick is over')
    gate.row(not has(brain:GetListOfUnits(categories.uel0201, false, false), mine)
        and has(ArmyBrains[2]:GetListOfUnits(categories.uel0201, false, false), theirs), 'and only the new one is anybody\'s')
    WaitTicks(1)
    gate.row(table.getn(heard) == 1 and not pcall(mine.GetEntityId, mine), 'then it goes')
    gate.row(brain:GetArmyStat('Units_Killed', 0).Value == lost, 'and nobody counts it as lost')

    -- What was shot by one that is gone still knows by whom, for that tick.
    local gun = place('uel0201', 20, 16)
    WaitTicks(2)
    local shell = gun:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', 0, 3, 0, 0, 1, 0)
    gun:Destroy()
    gate.row(shell:GetLauncher() == gun and not IsDestroyed(gun), 'a shot knows its launcher until the tick is over')

    -- A beam is an entity too, and has no Destroy of its own.
    local spider = place('url0402', 40, 24)
    WaitTicks(5)
    local beam
    for i = 1, spider:GetWeaponCount() do
        for _, b in spider:GetWeapon(i).Beams or {} do beam = beam or b.Beam end
    end
    heard = {}
    listen(beam, 'beam')
    beam:Destroy()
    gate.row(beam:BeenDestroyed() and beam:GetLauncher() == spider and table.getn(heard) == 0, 'a beam is there until the tick is over')
    WaitTicks(1)
    gate.row(table.getn(heard) == 1 and IsDestroyed(beam), 'and then it hears of its end like the others')
    gate.done()
end)
