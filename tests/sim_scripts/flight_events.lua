-- An aircraft's script hears that it takes off and lands (OnMotionVertEventChange, exe
-- 0x006c65a0, 0x006c69d5): the engine flames, the landing gear and the sounds hang on it, and a
-- parked plane sees half as far.
gate.want = 14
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
    local x, z = site(70)
    WaitTicks(20)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    -- What the engine tells the script of `unit`, in the order it does.
    local function listen(unit)
        local heard = { said = '', at = {} }
        local shipped = unit.OnMotionVertEventChange
        unit.OnMotionVertEventChange = function(self, new, old)
            heard.said = heard.said .. old .. '>' .. new .. ' '
            heard.at[new] = GetGameTick()
            heard.last = new
            return shipped(self, new, old)
        end
        heard.forget = function() heard.said = '' end
        return heard
    end

    local plane = place('uea0102', 15, 35)
    local sees = plane:GetBlueprint().Intel.VisionRadius
    local heard = listen(plane)
    IssueMove({ plane }, { x + 55, 0, z + 35 })
    WaitTicks(40)
    gate.row(heard.said == '' and plane:GetCurrentLayer() == 'Air' and plane:GetIntelRadius('Vision') == sees,
        'made by a script it is taken to be in the air: ' .. heard.said)
    gate.row(within(600, function() return heard.last == 'Bottom' end), 'without work it lands')
    gate.row(heard.said == 'Top>Down Down>Bottom ', 'told of the way down and of the ground: ' .. heard.said)
    gate.row(plane:GetCurrentLayer() == 'Land' and plane:GetIntelRadius('Vision') == sees / 2,
        'parked, it sees half as far: ' .. plane:GetIntelRadius('Vision') .. ' of ' .. sees)
    WaitTicks(50)
    gate.row(heard.said == 'Top>Down Down>Bottom ', 'and then of nothing more')
    heard.forget()
    IssueMove({ plane }, { x + 15, 0, z + 35 })
    WaitTicks(30)
    gate.row(heard.said == 'Bottom>Up Up>Top ', 'sent off, of the take-off: ' .. heard.said)
    gate.row(heard.at.Top - heard.at.Up == 1, 'which lasts one tick: ' .. heard.at.Top - heard.at.Up)
    gate.row(plane:GetIntelRadius('Vision') == sees, 'and it sees as far as before')

    -- As a factory does with what it builds.
    local hall, made = place('ueb0102', 55, 55), place('uea0102', 55, 55)
    heard = listen(made)
    local moves, shipped = '', made.OnMotionHorzEventChange
    made.OnMotionHorzEventChange = function(self, new, old)
        moves = moves .. old .. '>' .. new .. ' '
        return shipped(self, new, old)
    end
    made:AttachBoneTo(-2, hall, 0)
    WaitTicks(5)
    gate.row(heard.said == 'Top>Bottom ' and moves == '', 'one that is hung on something is down and does not move: ' ..
        heard.said .. moves)
    made:DetachFrom(true)
    WaitTicks(5)
    gate.row(heard.said == 'Top>Bottom Bottom>Up Up>Top ', 'let go, it takes off: ' .. heard.said)
    IssueMove({ made }, { x + 60, 0, z + 60 })

    local lift, tank = place('uea0107', 30, 15), place('uel0201', 45, 15)
    IssueMove({ lift }, { x + 32, 0, z + 15 })
    WaitTicks(30)
    local pilot, driver = listen(lift), listen(tank)
    IssueTransportLoad({ tank }, lift)
    gate.row(within(900, function() return tank:IsUnitState('Attached') end), 'a transport takes a tank')
    gate.row(string.find(pilot.said, 'Down>Hover') and not string.find(pilot.said, 'Bottom'),
        'it hovers over it: ' .. pilot.said)
    gate.row(driver.said == 'Top>Bottom ', 'the tank hears that it hangs: ' .. driver.said)
    pilot.forget()
    IssueMove({ lift }, { x + 30, 0, z + 60 })
    WaitTicks(60)
    gate.row(pilot.last == 'Top' and not string.find(pilot.said, 'Bottom'), 'and flies on at its height: ' .. pilot.said)
    gate.done()
end)
