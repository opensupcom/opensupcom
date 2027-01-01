-- A unit that is sacrificed gives SacrificeMassMult and SacrificeEnergyMult of its own price to
-- what is being built, by the scarcer of the two in the price of that (exe 0x00601c50), and is
-- gone. Its script hears of its end.
gate.want = 7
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
    local x, z = site(50)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 55, z + 55)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function wait(ticks, test)
        for _ = 1, ticks do
            if test() then return true end
            WaitTicks(1)
        end
        return test()
    end
    local heard = {}
    local function listen(unit, who, names)
        for _, event in names do
            local key, shipped = event, unit[event]
            unit[key] = function(self, a, b)
                table.insert(heard, who .. ' ' .. key)
                return shipped(self, a, b)
            end
        end
    end
    local function said() local text = table.concat(heard, ', ') heard = {} return text end
    local function victim(dx, dz)
        local unit = place('ual0105', dx, dz)
        listen(unit, 'victim', { 'OnStartSacrifice', 'OnStopSacrifice', 'OnDestroy' })
        return unit
    end

    -- A land factory, begun and left.
    local builder = place('ual0105', 5, 5)
    WaitTicks(3)
    IssueBuildMobile({ builder }, { x + 14, GetSurfaceHeight(x + 14, z + 8), z + 8 }, 'uab0101', {})
    wait(300, function() return builder.UnitBeingBuilt and builder.UnitBeingBuilt:GetFractionComplete() > 0.05 end)
    local building = builder.UnitBeingBuilt
    IssueClearCommands({ builder })
    WaitTicks(3)

    local own, other = __blueprints.ual0105.Economy, __blueprints.uab0101.Economy
    local share = math.min(own.BuildCostMass * own.SacrificeMassMult / other.BuildCostMass,
        own.BuildCostEnergy * own.SacrificeEnergyMult / other.BuildCostEnergy)
    local unit = victim(3, 25)
    WaitTicks(3)
    said()
    local before, health = building:GetFractionComplete(), building:GetHealth()
    IssueSacrifice({ unit }, building)
    WaitTicks(3)
    gate.row(said() == '' and not unit:BeenDestroyed(), 'it walks up first')
    -- What is left to itself falls to pieces, so the last look counts.
    wait(300, function()
        if heard[table.getn(heard)] ~= 'victim OnStopSacrifice' and not unit:BeenDestroyed() then
            before, health = building:GetFractionComplete(), building:GetHealth()
        end
        return unit:BeenDestroyed()
    end)
    WaitTicks(1) -- it goes at the end of that tick
    local text = said()
    gate.row(text == 'victim OnStartSacrifice, victim OnStopSacrifice, victim OnDestroy', 'it hears: ' .. text)
    local got = building:GetFractionComplete() - before
    gate.row(math.abs(got - share) < 0.001 and share > 0, 'the factory grew by ' .. got .. ', expected ' .. share)
    got = building:GetHealth() - health
    gate.row(math.abs(got - share * building:GetMaxHealth()) < 2, 'and by ' .. got .. ' health of ' .. building:GetMaxHealth())

    -- Called off in time it costs nothing.
    unit = victim(5, 12)
    WaitTicks(3)
    said()
    IssueSacrifice({ unit }, building)
    wait(200, function() return table.getn(heard) > 0 end)
    before = building:GetFractionComplete()
    IssueClearCommands({ unit })
    WaitTicks(15)
    text = said()
    local lost = before - building:GetFractionComplete()
    gate.row(text == 'victim OnStartSacrifice' and not unit:BeenDestroyed() and lost >= 0
        and lost <= 17 * 0.1 / math.max(other.BuildCostEnergy, other.BuildCostMass, other.BuildTime),
        'an order that is taken away: ' .. text .. ', and the factory has only lost ' .. lost)

    -- The last bit finishes the building, which falls to pieces a little until they are there.
    listen(building, 'building', { 'OnStopBeingBuilt' })
    said()
    local crew = {}
    for i = 1, math.ceil((1 - before) / share + 0.2) do table.insert(crew, victim(3 + 3 * math.mod(i, 4), 18 + 2 * math.floor(i / 4))) end
    WaitTicks(3)
    IssueSacrifice(crew, building)
    wait(900, function() return building:GetFractionComplete() == 1 end)
    WaitTicks(15)
    text = said()
    gate.row(building:GetFractionComplete() == 1 and not building:IsBeingBuilt()
        and string.find(text, 'building OnStopBeingBuilt'), table.getn(crew) .. ' of them finish it')

    -- What a factory has on its pad is reached beside the factory, its creator (exe 0x0060213d).
    local hall = place('uab0101', 35, 35)
    WaitTicks(3)
    hall:SetBuildRate(0.01)
    IssueBuildFactory({ hall }, 'ual0201', 1)
    wait(50, function() return hall.UnitBeingBuilt end)
    unit = victim(20, 35)
    local begin, off = unit.OnStartSacrifice, nil
    unit.OnStartSacrifice = function(self, what)
        local p, q = self:GetPosition(), hall:GetPosition()
        off = math.max(math.abs(p[1] - q[1]), math.abs(p[3] - q[3]))
        return begin(self, what)
    end
    IssueSacrifice({ unit }, hall.UnitBeingBuilt)
    wait(400, function() return off end)
    local half = __blueprints.uab0101.Physics.SkirtSizeX / 2
    gate.row(off and off > half, 'for a unit on a pad it stands ' .. tostring(off) .. ' from the middle of the factory, half of that is ' .. half)
    gate.done()
end)
