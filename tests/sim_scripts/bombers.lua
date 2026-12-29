-- Every bomber of the game comes over its target, lets its bombs go and hits: a building that
-- stands and then a tank that drives to and fro. The attack run is retail's (exe 0x006c3830,
-- 0x006db8db).
local TYPES = { 'uea0103', 'ura0103', 'uaa0103', 'xsa0103', 'dea0202', 'xsa0202',
    'uea0304', 'ura0304', 'uaa0304', 'xsa0304', 'xsa0402' }
gate.want = 2 * table.getn(TYPES) + 3
gate.ticks = 3500

local FULL = 10000000

-- Level dry ground, 130 from the others.
local taken = {}
local function dry()
    for z = 70, 950, 10 do
        for x = 70, 950, 10 do
            local good, h = true, GetTerrainHeight(x, z)
            for _, t in taken do good = good and VDist2(x, z, t[1], t[2]) > 130 end
            if good then
                for dx = -14, 14, 7 do
                    for dz = -14, 14, 7 do
                        local g = GetTerrainHeight(x + dx, z + dz)
                        good = good and math.abs(g - h) < 2.5 and g > GetSurfaceHeight(x + dx, z + dz) - 0.01
                    end
                end
            end
            if good and table.getn(GetUnitsInRect(Rect(x - 40, z - 40, x + 40, z + 40)) or {}) > 0 then good = false end
            if good then
                table.insert(taken, { x, z })
                return x, z
            end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local fights, moving = {}, 0
    for _, bp in TYPES do
        local x, z = dry()
        table.insert(fights, { bp = bp, x = x, z = z })
    end
    local function round(foe, drives)
        for _, f in fights do
            local y = GetTerrainHeight(f.x, f.z)
            f.target = CreateUnitHPR(foe, 'ARMY_2', f.x, y, f.z, 0, 0, 0)
            f.target:SetMaxHealth(FULL)
            f.target:SetHealth(f.target, FULL)
            f.target:SetFireState(1)
            if drives then
                for _ = 1, 40 do
                    IssueMove({ f.target }, { f.x + 12, y, f.z })
                    IssueMove({ f.target }, { f.x - 12, y, f.z })
                end
            end
            f.bomber = CreateUnitHPR(f.bp, 'ARMY_1', f.x, y + 18, f.z - 60, 0, 0, 0)
            f.bomber:SetCanBeKilled(false)
            f.passes, f.bombs, f.straight, f.hits, f.last, f.nearing, f.health = 0, 0, 0, 0, 1e9, true, FULL
            for i = 1, f.bomber:GetWeaponCount() do
                local gun = f.bomber:GetWeapon(i)
                if gun:GetBlueprint().NeedToComputeBombDrop then
                    local make, fight = gun.CreateProjectileAtMuzzle, f
                    gun.CreateProjectileAtMuzzle = function(self, muzzle)
                        fight.bombs = fight.bombs + 1
                        local bomb = make(self, muzzle)
                        -- It leaves level, straight at the target (exe 0x006a2087).
                        if bomb and not bomb:BeenDestroyed() then
                            local vx, vy, vz = bomb:GetVelocity()
                            local p, q = fight.bomber:GetPosition(), fight.target:GetPosition()
                            local x, z = q[1] - p[1], q[3] - p[3]
                            local speed = math.sqrt(vx * vx + vy * vy + vz * vz)
                            if (vx * x + vz * z) / (speed * math.sqrt(x * x + z * z)) > 0.999 then
                                fight.straight = fight.straight + 1
                            end
                        end
                        return bomb
                    end
                end
            end
            IssueAttack({ f.bomber }, f.target)
        end
        for _ = 1, 1200 do
            WaitTicks(1)
            for _, f in fights do
                if f.bomber:IsUnitState('Moving') then moving = moving + 1 end
                local p, q = f.bomber:GetPosition(), f.target:GetPosition()
                local away = VDist2(p[1], p[3], q[1], q[3])
                if away > f.last and f.nearing then
                    f.nearing = false
                    if f.last < 15 then f.passes = f.passes + 1 end
                elseif away < f.last then
                    f.nearing = true
                end
                f.last = away
                local health = f.target:GetHealth()
                if health < f.health then f.hits = f.hits + 1 end
                f.health = health
            end
        end
        local hit = 0
        for _, f in fights do
            if f.hits > 0 then hit = hit + 1 end
            -- A small bomb may miss a tank that drives; a building it hits.
            gate.row(f.passes > 2 and f.bombs > 0 and (drives or f.hits > 0), f.bp .. ' against ' .. foe .. ': ' .. f.passes .. ' passes, '
                .. f.bombs .. ' bombs, damage in ' .. f.hits .. ' ticks')
            f.bomber:Destroy()
            f.target:Destroy()
        end
        if not drives then
            local bombs, straight = 0, 0
            for _, f in fights do bombs, straight = bombs + f.bombs, straight + f.straight end
            gate.row(straight > bombs * 0.95, straight .. ' of ' .. bombs .. ' bombs left level and straight at the building')
        end
        if drives then gate.row(hit * 2 > table.getn(fights), hit .. ' of ' .. table.getn(fights) .. ' kinds hit the tank') end
        WaitTicks(60)
    end
    round('ueb1106', false)
    round('uel0201', true)
    -- An attack is not a move (0x102029af): FAF's fighter-bombers ask.
    gate.row(moving == 0, "IsUnitState('Moving') said yes in " .. moving .. ' ticks')
    gate.done()
end)
