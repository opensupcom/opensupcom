-- The seven that build while they are at sea, in the air or on the road: Fatboy, Atlantis,
-- Tempest, Czar and the three carriers. In the original each is its own factory. FAF hangs a
-- second unit on it, which cannot move, takes the orders to build and works them off while the
-- ship goes about its own (ExternalFactoryComponent). Only what can move waits while something
-- carries it (exe 0x006b1ea0, 0x0059fa58).
gate.want = 0
gate.ticks = 40000
local function row(ok, text)
    gate.want = gate.want + 1
    gate.row(ok, text)
end

local SHIPS = { 'uel0401', 'ues0401', 'uas0401', 'uaa0310', 'uas0303', 'urs0303', 'xss0303' }
local SIZE = 64

local function has(id, category) return __blueprints[id].CategoriesHash[category] end
local function alive(unit) return unit and not unit:BeenDestroyed() and not unit:IsDead() end
local function orders(unit) return alive(unit) and table.getn(unit:GetCommandQueue()) or 0 end
-- An army is given back what it has spent on every tick, and what is missing then is
-- what was spent. What a job gives back when it is done comes in on the next.
local full
local function fill()
    local brain, other = ArmyBrains[1], ArmyBrains[2]
    local spent = full and full - brain:GetEconomyStored('MASS') or 1e6
    if spent > 0 then brain:GiveResource('MASS', spent) else brain:TakeResource('MASS', -spent) end
    brain:GiveResource('ENERGY', 1e7)
    other:GiveResource('MASS', 1e6)
    other:GiveResource('ENERGY', 1e7)
    return spent
end
local function within(ticks, test)
    local sum = 0
    for tick = 0, ticks do
        if test() then return tick, sum end
        WaitTicks(1)
        sum = sum + fill()
    end
    return nil, sum
end
local function wait(ticks) within(ticks, function() return false end) end
local function site(wet)
    for z = 40, 984 - SIZE, 8 do
        for x = 40, 984 - SIZE, 8 do
            local good = true
            for dz = 0, SIZE, 4 do
                for dx = 0, SIZE, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    if wet then good = GetSurfaceHeight(x + dx, z + dz) - ground > 8
                    else good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2 end
                    if not good then break end
                end
                if not good then break end
            end
            if good and not (GetUnitsInRect(Rect(x, z, x + SIZE, z + SIZE)) or {})[1] then return x + SIZE / 2, z + SIZE / 2 end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(60)
    local brain, other = ArmyBrains[1], ArmyBrains[2]
    for _, unit in brain:GetListOfUnits(categories.COMMAND, false) do unit:SetProductionActive(false) end
    for _, b in { brain, other } do b:GiveStorage('ENERGY', 1e7) end
    WaitTicks(2)
    fill()
    WaitTicks(3)
    full = brain:GetEconomyStored('MASS')
    local dry, sea = { site() }, { site(true) }
    local function ship_of(id, army)
        local at = has(id, 'NAVAL') and sea or dry
        local ship = CreateUnitHPR(id, army or 'ARMY_1', at[1], GetSurfaceHeight(at[1], at[2]), at[2], 0, 0, 0)
        WaitTicks(12)
        return ship, ship.ExternalFactory or ship
    end
    -- The cheapest it builds, and the biggest.
    local function products(hall)
        local cheap, big
        for id, bp in __blueprints do
            if type(id) == 'string' and bp.Economy and (bp.Economy.BuildCostMass or 0) > 0 and bp.CategoriesHash.MOBILE and hall:CanBuild(id) then
                if not cheap or bp.Economy.BuildCostMass < __blueprints[cheap].Economy.BuildCostMass
                    or bp.Economy.BuildCostMass == __blueprints[cheap].Economy.BuildCostMass and id < cheap then cheap = id end
                if not big or bp.SizeX * bp.SizeZ > __blueprints[big].SizeX * __blueprints[big].SizeZ
                    or bp.SizeX * bp.SizeZ == __blueprints[big].SizeX * __blueprints[big].SizeZ and id < big then big = id end
            end
        end
        return cheap, big
    end
    local function order(hall, id, count)
        hall:SetBuildRate(__blueprints[id].Economy.BuildTime / 4) -- in forty ticks
        IssueBuildFactory({ hall }, id, count)
    end
    local function made(id, b)
        local found = {}
        for _, unit in (b or brain):GetListOfUnits(categories[id], false) or {} do
            if alive(unit) and unit:GetFractionComplete() == 1 then table.insert(found, unit) end
        end
        return found
    end
    local function clear()
        for _, b in { brain, other } do
            for _, unit in b:GetListOfUnits(categories.ALLUNITS - categories.COMMAND, false) or {} do
                if not unit:BeenDestroyed() then unit:Destroy() end
            end
        end
        WaitTicks(5)
    end
    -- In the hold, or somewhere it may be.
    local function place(unit, ship)
        if unit:IsUnitState('Attached') then return 'in the hold' end
        local p, q = unit:GetPosition(), ship:GetPosition()
        local far = math.floor(VDist2(p[1], p[3], q[1], q[3]) + 0.5)
        if unit:GetCurrentLayer() == 'Air' then return far .. ' away in the air' end
        return far .. ' away on ' .. unit:GetCurrentLayer() .. (gate.may_stand(unit, p[1], p[3]) and '' or ' WHERE IT MAY NOT BE')
    end

    for _, id in SHIPS do
        local ship, hall = ship_of(id)
        local cheap, big = products(hall)
        local own = hall ~= ship
        -- FAF's hangs on a bone behind the ship, or above its deck.
        if own then
            local p, q = hall:GetPosition(), ship:GetPosition(ship.FactoryAttachBone)
            local off = VDist2(p[1], p[3], q[1], q[3])
            row(off < 0.5, id .. "'s factory is " .. off .. ' from its bone, that is ' .. VDist2(q[1], q[3], ship:GetPosition()[1], ship:GetPosition()[3])
                .. ' from the middle of the ship')
        end

        -- Standing still: both come out, and are paid for.
        local mass, wanted, said = 0, 0, ''
        for _, what in { cheap, big } do
            order(hall, what, 1)
            local ticks, sum = within(400, function() return table.getn(made(what)) > 0 and orders(hall) == 0 end)
            wait(60)
            local unit = made(what)[1]
            mass, wanted = mass + sum, wanted + __blueprints[what].Economy.BuildCostMass
            said = said .. ' ' .. what .. (unit and ' after ' .. tostring(ticks) .. ' ' .. place(unit, ship) or ' NOT') .. ','
        end
        row(not string.find(said, 'NOT'), id .. ' builds' .. said .. ' for ' .. math.floor(mass + 0.5) .. ' mass of ' .. wanted)
        -- In whole ticks, forty of them for each: the last may be for a rest.
        row(mass > 0.999 * wanted and mass < (1 + 1.01 / 40) * wanted, id .. ' pays what they cost, to the tick')
        clear()

        -- Under way.
        ship, hall = ship_of(id)
        local at = { unpack(ship:GetPosition()) }
        local x, z = at[1], at[3] - 28
        IssueMove({ ship }, { x, GetSurfaceHeight(x, z), z })
        WaitTicks(5)
        order(hall, cheap, 2)
        local both = 0
        local ticks = within(1500, function()
            if ship:IsUnitState('Moving') and hall:IsUnitState('Building') then both = both + 1 end
            return table.getn(made(cheap)) == 2 and orders(hall) == 0 and orders(ship) == 0
        end)
        local p = ship:GetPosition()
        row(ticks and VDist2(p[1], p[3], x, z) < 8 and (both > 10) == own, id .. ' is told to go and to build two: arrives and has built them after '
            .. tostring(ticks) .. ' ticks, ' .. both .. ' of them doing both')
        clear()

        -- Killed at work: what was begun goes with it, and the factory too.
        ship, hall = ship_of(id)
        order(hall, cheap, 1)
        wait(25)
        local begun = hall.UnitBeingBuilt
        local part = alive(begun) and begun:GetFractionComplete() or 0
        local hangs = begun and (begun:GetParent() == ship or not own) -- not in every one of the original's
        ship:Kill()
        local gone = within(1500, function() return not alive(begun) and (not own or hall:BeenDestroyed()) and ship:BeenDestroyed() end)
        row(part > 0 and part < 1 and hangs and gone, id .. ' killed at work, with ' .. math.floor(100 * part) .. ' of 100 done '
            .. (hangs and 'hanging on it' or 'NOT hanging on it') .. ': all gone after ' .. tostring(gone) .. ' ticks')
        clear()

        -- Given away at work.
        ship, hall = ship_of(id)
        order(hall, cheap, 1)
        wait(25)
        import('/lua/SimUtils.lua').TransferUnitsOwnership({ ship }, 2)
        WaitTicks(12)
        local theirs = other:GetListOfUnits(categories[id], false)[1]
        local new_hall = theirs and (theirs.ExternalFactory or theirs)
        local left = ''
        for _, unit in brain:GetListOfUnits(categories.ALLUNITS - categories.COMMAND, false) or {} do left = left .. ' ' .. unit:GetUnitId() end
        -- FAF begins there what was begun here, and pauses it.
        local again = new_hall and alive(new_hall.UnitBeingBuilt) and 1 or 0
        if new_hall then
            for _, unit in { new_hall, theirs } do unit:SetPaused(false) end
            order(new_hall, cheap, 1)
        end
        ticks = new_hall and within(600, function() return table.getn(made(cheap, other)) == again + 1 and orders(new_hall) == 0 end)
        row(ticks and left == '' and new_hall:GetArmy() == 2, id .. ' given away builds for its new army after ' .. tostring(ticks) .. ' ticks, ' .. (again == 1 and 'and what was begun, ' or '') .. 'left behind:' .. left)
        clear()

        -- Under water.
        if __blueprints[id].General.CommandCaps.RULEUCC_Dive then
            ship, hall = ship_of(id)
            gate.order({ ship }, 'Dive', at[1], at[3])
            within(300, function() return ship:GetCurrentLayer() == 'Sub' end)
            wait(60)
            local may = hall:CanBuild(cheap)
            order(hall, cheap, 1)
            ticks = within(300, function() return table.getn(made(cheap)) > 0 end)
            row((ticks ~= nil) == may, id .. ' in layer ' .. ship:GetCurrentLayer() .. ' may ' .. (may and '' or 'not ') .. 'build and does ' .. (ticks and 'after ' .. ticks .. ' ticks' or 'not'))
            clear()
        end
    end

    -- Where it goes, what they build. A factory's rally point is a place on the map: 5 in front
    -- of where the factory was made (exe 0x005a5b01) until somebody sets another, and it stays
    -- there when the ship drives on. The engine gives the orders of the factory to what it has
    -- built, but not those of a factory that can move (0x00600e50): a Fatboy of vanilla sends
    -- its units off behind it, and there they stay.
    local function far(unit, place)
        local p = unit:GetPosition()
        return VDist2(p[1], p[3], place[1], place[3])
    end
    local function same(a, b) return a and b and VDist2(a[1], a[3], b[1], b[3]) < 0.01 end
    local function told(unit, place)
        for _, order in unit:GetCommandQueue() do
            if same({ order.x, order.y, order.z }, place) then return true end
        end
        return false
    end
    local function drive(ship, x, z)
        IssueMove({ ship }, { x, GetSurfaceHeight(x, z), z })
        return within(1500, function() return orders(ship) == 0 end)
    end
    local function rally(hall, x, z)
        local place = { x, GetSurfaceHeight(x, z), z }
        IssueClearFactoryCommands({ hall }) -- a rally point is added to the others
        IssueFactoryRallyPoint({ hall }, place)
        return place
    end
    -- Until so many are built, let go and have nothing left to do; and how many of them
    -- had the order to go to that place.
    local function rest(ship, hall, id, count, place)
        local sent = {}
        local ticks = within(1500, function()
            local units = made(id)
            local still = table.getn(units) == count and orders(hall) == 0
            for _, unit in units do
                if told(unit, place) then sent[unit:GetEntityId()] = true end
                still = still and orders(unit) == 0 and unit:GetParent() ~= ship
            end
            return still
        end)
        return ticks, table.getsize(sent)
    end
    local function short(n) return math.floor(10 * n + 0.5) / 10 end
    -- By the place and not by the ship, which is more than four times as far from it.
    local function by(units, place, ship)
        local worst = 0
        for _, unit in units do worst = math.max(worst, far(unit, place)) end
        return table.getn(units) > 0 and 4 * worst < far(ship, place),
            short(worst) .. ' away from it at the most, the ship ' .. short(far(ship, place))
    end

    local ship, hall = ship_of('uel0401')
    local cheap = products(hall)
    local at = { unpack(ship:GetPosition()) }
    if hall ~= ship then
        local first = { unpack(hall:GetRallyPoint()) }

        -- It is built on the way, on the pad.
        order(hall, cheap, 1)
        hall:SetBuildRate(__blueprints[cheap].Economy.BuildTime / 20) -- in two hundred ticks
        IssueMove({ ship }, { at[1], at[2], at[3] - 28 })
        local from, off, gone = nil, 0, 0
        within(600, function()
            local unit = hall.UnitBeingBuilt
            if not alive(unit) or unit:GetFractionComplete() == 1 then return from end
            if unit:GetParent() ~= ship then return false end
            -- It is on the pad from the tick after the one it was put there.
            if from then off = math.max(off, far(unit, ship:GetPosition(ship.BuildAttachBone)))
            else from = { unpack(ship:GetPosition()) } end
            gone = far(ship, from)
            return false
        end)
        row(from and 10 * off < gone, 'uel0401 drives ' .. short(gone) .. ' while it builds, and what it builds is never more than '
            .. short(off) .. ' off its pad')

        -- Nobody has set a rally point: this one and the next go to the first.
        within(1500, function() return orders(ship) == 0 end)
        order(hall, cheap, 1)
        local ticks, sent = rest(ship, hall, cheap, 2, first)
        local good, said = by(made(cheap), first, ship)
        row(ticks and sent == 2 and good and same(hall:GetRallyPoint(), first) and 2 * VDist2(first[1], first[3], at[1], at[3]) < far(ship, first),
            'uel0401 has driven on, and nobody has set a rally point: ' .. sent .. ' of 2 units are sent to where it was made, ' .. said)
        for _, unit in made(cheap) do unit:Destroy() end
        WaitTicks(2)

        -- One is set beside the ship, and that drives on.
        local mine = rally(hall, at[1] + 16, at[3] - 28)
        drive(ship, at[1] - 24, at[3] + 20)
        order(hall, cheap, 2)
        ticks, sent = rest(ship, hall, cheap, 2, mine)
        good, said = by(made(cheap), mine, ship)
        row(ticks and sent == 2 and good and same(hall:GetRallyPoint(), mine),
            'uel0401 has driven on from the rally point of its factory: ' .. sent .. ' of 2 units are sent there, ' .. said)
    else
        drive(ship, at[1], at[3] - 28)
        local mine = rally(ship, at[1] + 24, at[3] + 24)
        order(ship, cheap, 1)
        local ticks, sent = rest(ship, ship, cheap, 1, mine)
        local unit = made(cheap)[1]
        local p, heading = ship:GetPosition(), ship:GetHeading()
        local q = unit and unit:GetPosition() or p
        local ahead = (q[1] - p[1]) * math.sin(heading) + (q[3] - p[3]) * math.cos(heading)
        row(ticks and same(ship:GetRallyPoint(), mine) and sent == 0 and ahead < 0 and 2 * far(unit, p) < far(unit, mine),
            'uel0401 has a rally point from a script and tells nobody: ' .. sent .. ' of 1 unit is sent there, it stays ' .. short(-ahead) .. ' behind the ship')
    end
    clear()

    -- FAF's carriers keep an aircraft that is finished, or let it out at once, as the
    -- player has set it (a right-click on the button that lets them out). The Tempest is
    -- given the switch as well, but no button and no hold: its ships are sent off anyway.
    for _, id in SHIPS do
        local toggles = __blueprints[id].General.StatToggles
        if toggles and toggles.AutoDeploy then
            ship, hall = ship_of(id)
            cheap = products(hall)
            local p = ship:GetPosition()
            local mine = rally(hall, p[1] + 24, p[3] - 24)
            local hold = __blueprints[id].Transport
            hold = hold and (hold.StorageSlots or 0) > 0
            local kept
            local function inside() return alive(kept) and kept:IsUnitState('Attached') and orders(kept) == 0 end
            if hold then
                order(hall, cheap, 1)
                within(400, function() return table.getn(made(cheap)) == 1 and orders(hall) == 0 end)
                wait(10)
                kept = made(cheap)[1]
                row(inside(), id .. ' keeps what it has built, without orders')
            end

            import('/lua/simcallbacks.lua').DoCallback('SetStatByCallback', { AutoDeploy = true }, { ship })
            order(hall, cheap, 1)
            local plane, sent, near = nil, false, far(ship, mine)
            -- Not until its order is over: an aircraft's is as far off as it flies in a second
            -- (CUnitMotion::AtTarget, Moho 0x102980c0), and it goes on to the place.
            local ticks = within(900, function()
                for _, unit in made(cheap) do if unit ~= kept then plane = unit end end
                if not plane then return false end
                sent = sent or told(plane, mine)
                near = math.min(near, far(plane, mine))
                return 4 * near < far(ship, mine)
            end)
            row(ticks and sent and (inside() or not hold), id .. (hold and ' lets the next one out at once' or ' has no hold')
                .. ': what it builds ' .. (sent and 'is' or 'is NOT') .. ' sent to the rally point and comes as near as ' .. short(near)
                .. ', the ship is ' .. short(far(ship, mine)) .. ' from it')
            clear()
        end
    end
    gate.done()
end)
