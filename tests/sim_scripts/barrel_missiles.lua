-- What homes leaves along the barrel, as every shot does in the original (exe 0x006dd04e),
-- unless the blueprint asks for the firing solution. The turret of the Aeon missile ship stands
-- steep and cannot move, and the script steers the missile over.
gate.want = 5
gate.ticks = 8000

local function angle(ax, ay, az, bx, by, bz)
    local cos = (ax * bx + ay * by + az * bz) / math.sqrt((ax * ax + ay * ay + az * az) * (bx * bx + by * by + bz * bz))
    return math.acos(math.max(-1, math.min(1, cos))) * 180 / math.pi
end

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    local x, z
    for tz = 60, 800, 20 do
        for tx = 60, 700, 20 do
            if not x and table.getn(GetUnitsInRect(Rect(tx - 10, tz - 10, tx + 230, tz + 110)) or {}) == 0 then x, z = tx, tz end
        end
    end
    -- Water in the west, and land in the east to shoot at.
    FlattenMapRect(x, z, 110, 100, sea - 15)
    FlattenMapRect(x + 110, z, 110, 100, sea + 3)
    for _, prop in GetReclaimablesInRect(Rect(x, z, x + 220, z + 100)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(5)

    -- Who shoots, at what, and what its shots did as they left.
    local function salvo(id, dx, label, target)
        local u = CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + 50), z + 50, 0, 0, 0)
        u:SetCanTakeDamage(false)
        WaitTicks(20)
        local shots, off, steep, pitch = {}, 0, -90
        for i = 1, u:GetWeaponCount() do
            local gun = u:GetWeapon(i)
            local bp = gun:GetBlueprint()
            if string.find(bp.Label, label, 1, true) then
                pitch = bp.TurretPitch
                local make = gun.CreateProjectileAtMuzzle
                gun.CreateProjectileAtMuzzle = function(self, muzzle)
                    local shot = make(self, muzzle)
                    if shot and not shot:BeenDestroyed() then
                        local vx, vy, vz = shot:GetVelocity()
                        local bx, by, bz = u:GetBoneDirection(muzzle)
                        off = math.max(off, angle(vx, vy, vz, bx, by, bz))
                        steep = math.max(steep, math.atan2(vy, math.sqrt(vx * vx + vz * vz)) * 180 / math.pi)
                        table.insert(shots, { shot = shot })
                    end
                    return shot
                end
            end
        end
        local enough, came, since = nil, 0, 0
        IssueAttack({ u }, target)
        for tick = 1, 900 do
            WaitTicks(1)
            local flying = 0
            for _, one in shots do
                if not one.shot:BeenDestroyed() then
                    one.last = { unpack(one.shot:GetPosition()) }
                    flying = flying + 1
                end
            end
            if table.getn(shots) > came then came, since = table.getn(shots), tick end
            -- This salvo and no other; but all of it, for without the order no more of it begins.
            if shots[4] and not enough and tick > since + 10 then
                enough = true
                IssueClearCommands({ u })
                u:SetFireState(1)
            end
            if enough and flying == 0 then break end
        end
        u:Destroy()
        return shots, off, steep, pitch
    end

    local place = Vector(x + 170, GetSurfaceHeight(x + 170, z + 50), z + 50)
    local shots, off, steep, pitch = salvo('xas0306', 50, 'MissileRack', place)
    local n = table.getn(shots)
    gate.row(n >= 4 and off < 3, 'the missile ship sends ' .. n .. ' missiles, up to ' .. off .. ' degrees off its barrel')
    gate.row(n >= 4 and math.abs(steep - pitch) < 3, 'its turret rises to ' .. pitch .. ' degrees, and so do they, to ' .. steep)
    local near, far = 0, ''
    for _, one in shots do
        local by = one.last and VDist2(one.last[1], one.last[3], place[1], place[3]) or 999
        if by < 10 then near = near + 1 end
        far = far .. string.format(' %.0f', by)
    end
    gate.row(n >= 4 and near * 4 >= n * 3, near .. ' of them come down at the place, 120 away; they end' .. far .. ' from it')

    local ship = CreateUnitHPR('ues0201', 'ARMY_2', x + 80, GetSurfaceHeight(x + 80, z + 50), z + 50, 0, 0, 0)
    ship:SetFireState(1)
    ship:SetMaxHealth(1000000)
    ship:SetHealth(ship, 1000000)
    WaitTicks(5)
    local health = ship:GetHealth()
    shots, off = salvo('xsb2205', 45, 'TorpedoTurrets', ship)
    n = table.getn(shots)
    gate.row(n >= 4 and off < 3, 'a torpedo launcher sends ' .. n .. ' torpedoes, up to ' .. off .. ' degrees off its barrel')
    -- They split when they enter the water, and the halves go on.
    WaitTicks(100)
    gate.row(ship:GetHealth() < health, 'they take ' .. health - ship:GetHealth() .. ' off the ship 35 away')
    gate.done()
end)
