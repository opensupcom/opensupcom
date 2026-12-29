-- Every experimental that fights is fielded once. It is told to attack-move or attack, reaches
-- its enemies, and destroys them with its own weapons.
local LAND = { 'uel0401', 'url0402', 'ual0401', 'xsl0401', 'xrl0403' }
local AIR = { 'uaa0310', 'ura0401', 'xsa0402' }
gate.want = table.getn(LAND) + table.getn(AIR)
gate.ticks = 4000

local taken = {}
-- Level dry ground, 26 around, away from the others and from anybody's units.
local function field()
    for z = 60, 960, 10 do
        for x = 60, 960, 10 do
            local good, h = true, GetTerrainHeight(x, z)
            for _, t in taken do good = good and VDist2(x, z, t[1], t[2]) > 150 end
            if good then
                for dx = -26, 26, 13 do
                    for dz = -26, 26, 13 do
                        local g = GetTerrainHeight(x + dx, z + dz)
                        good = good and math.abs(g - h) < 3 and g > GetSurfaceHeight(x + dx, z + dz) - 0.01
                    end
                end
            end
            if good then
                table.insert(taken, { x, z })
                return x, z
            end
        end
    end
end

ForkThread(function()
    WaitTicks(1)
    local fights = {}
    local function fight(bp, air)
        local x, z = field()
        if not x then
            gate.row(false, bp .. ': no field')
            return
        end
        local y = GetTerrainHeight(x, z)
        local foes = {}
        for i = 1, 6 do
            local foe = CreateUnitHPR('uel0201', 'ARMY_2', x - 9 + 3 * i, y, z + 14, 0, 0, 0)
            foe:SetFireState(1)
            table.insert(foes, foe)
        end
        local one = CreateUnitHPR(bp, 'ARMY_1', x, y, z - 18, 0, 0, 0)
        one:SetCanTakeDamage(false)
        for _, foe in foes do IssueAttack({ one }, foe) end
        table.insert(fights, { bp = bp, one = one, foes = foes, from = table.copy(one:GetPosition()), shots = 0 })
    end
    for _, bp in LAND do fight(bp) end
    for _, bp in AIR do fight(bp, true) end
    local ticks = 0
    for _ = 1, 1500 do
        WaitTicks(1)
        ticks = ticks + 1
        local left = 0
        for _, f in fights do
            if not f.done then
                f.dead = 0
                for _, foe in f.foes do if foe.Dead or foe:BeenDestroyed() then f.dead = f.dead + 1 end end
                if f.dead == table.getn(f.foes) then f.done = ticks else left = left + 1 end
            end
        end
        if left == 0 then break end
    end
    for _, f in fights do
        gate.row(f.done and not f.one.Dead, f.bp .. ' destroyed ' .. f.dead .. ' of 6 tanks'
            .. (f.done and ' in ' .. f.done .. ' ticks' or '') .. ', on ' .. f.one:GetCurrentLayer())
    end
    gate.done()
end)
