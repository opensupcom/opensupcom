-- Its orders taken away, and at once an order to go where the unit was going already: it goes
-- on, although it is still braking. And a Stop goes behind the other orders, so a commander
-- that is called home with Stop and Move every 7 seconds walks on.
gate.want = 4
gate.ticks = 1200

local function put(bp, x, z) return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0) end
local function site(length)
    for z = 60, 960, 8 do
        for x = 60, 960 - length, 8 do
            local good = true
            for dx = -8, length + 8, 4 do
                for dz = -8, 8, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x - 10, z - 10, x + length + 10, z + 10)) or {}) == 0 then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(50)
    for _, bp in { 'uel0001', 'uel0201', 'uel0105' } do
        local unit = put(bp, x, z)
        unit:SetFireState(1)
        local goal = { x + 40, GetSurfaceHeight(x + 40, z), z }
        IssueMove({ unit }, goal)
        WaitTicks(40)
        IssueClearCommands({ unit })
        IssueMove({ unit }, goal)
        local n = 0
        while not unit:IsIdleState() and n < 330 do WaitTicks(1) n = n + 1 end
        local p = unit:GetPosition()
        gate.row(VDist2(p[1], p[3], goal[1], goal[3]) < 3,
            string.format('%s is %.0f from where it was sent, %d ticks after', bp, VDist2(p[1], p[3], goal[1], goal[3]), n))
        unit:Destroy()
        WaitTicks(2)
    end
    local unit = put('uel0201', x, z)
    IssueMove({ unit }, { x + 40, GetSurfaceHeight(x + 40, z), z })
    WaitTicks(30)
    IssueStop({ unit })
    local slowest = 100
    for _ = 1, 15 do
        local was = unit:GetPosition()[1]
        WaitTicks(1)
        slowest = math.min(slowest, unit:GetPosition()[1] - was)
    end
    gate.row(slowest > 0.1, 'a Stop behind a move does not halt it: at least ' .. slowest .. ' a tick')
    gate.done()
end)
