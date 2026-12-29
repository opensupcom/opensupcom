-- A unit's script hears OnTerrainTypeChange(new, old) when it comes onto another kind of
-- ground, with the two tables of TerrainTypes.lua (exe 0x006b05e0). FAF keeps the new one in
-- self.TerrainType and makes its tread marks and dust by it.
gate.want = 5
gate.ticks = 1500

local function dry(x, z) return GetSurfaceHeight(x, z) == GetTerrainHeight(x, z) end

-- Level ground of two kinds next to each other: from x to x + 24.
local function border()
    for z = 60, 960, 6 do
        for x = 60, 930, 6 do
            if GetTerrainType(x, z) ~= GetTerrainType(x + 24, z) then
                local good, h = true, GetTerrainHeight(x, z)
                for d = -2, 26, 2 do
                    for e = -4, 4, 4 do
                        good = good and dry(x + d, z + e) and math.abs(GetTerrainHeight(x + d, z + e) - h) < 1.5
                            and not GetTerrainType(x + d, z + e).Blocking
                    end
                end
                if good then return x, z end
            end
        end
    end
    error('no two kinds of ground side by side')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = border()
    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    local heard = {}
    local shipped = tank.OnTerrainTypeChange
    tank.OnTerrainTypeChange = function(self, new, old)
        table.insert(heard, { new = new, old = old, at = self:GetPosition() })
        return shipped(self, new, old)
    end
    local before = GetTerrainType(x, z)
    WaitTicks(10)
    gate.row(table.getn(heard) == 0, 'a tank that stands still hears nothing')
    IssueMove({ tank }, { x + 24, 0, z })
    for _ = 1, 300 do
        WaitTicks(1)
        if tank:GetPosition()[1] > x + 22 then break end
    end
    gate.row(table.getn(heard) > 0, 'it drove to x = ' .. tank:GetPosition()[1] .. ' and heard of ' .. table.getn(heard) .. ' changes')
    gate.row(heard[1] and heard[1].old == before, 'the first was from the ground it was made on, ' .. before.Name)
    -- What it hears is the ground under it: one of the cells it touches.
    local right, chained = 0, 0
    for i, h in heard do
        local under = false
        for d = -1, 1 do
            for e = -1, 1 do
                under = under or GetTerrainType(h.at[1] + d, h.at[3] + e) == h.new
            end
        end
        if under then right = right + 1 end
        if i == 1 or heard[i - 1].new == h.old then chained = chained + 1 end
    end
    gate.row(right > 0 and right == table.getn(heard), 'each names the ground under it: ' .. right)
    gate.row(chained > 0 and chained == table.getn(heard), 'and the one before it: ' .. chained)
    gate.done()
end)
