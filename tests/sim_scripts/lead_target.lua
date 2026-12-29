-- A gun aims where a moving target will be, unless its blueprint says otherwise. Few write
-- LeadTarget. High-arc artillery is in the air for five seconds and needs the right time most.
gate.want = 10
gate.ticks = 8000

local function strip(len, wide)
    for z = 60, 960 - wide, 8 do
        for x = 40, 984 - len, 8 do
            local good = true
            for dz = 0, wide, 6 do
                for dx = 0, len, 6 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2.5
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no strip')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = strip(110, 34)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 120, z + 44)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    -- A tank drives past in a straight line. Each shell is asked how far along that line from
    -- the tank it came down. The gun stands level: what shoots nearly straight up has to turn
    -- its turret far for a small tilt of its hull, and the hull turns by the bearing on the map
    -- alone (exe 0x006c89c5).
    FlattenMapRect(x + 52, z, 6, 6, GetTerrainHeight(x + 55, z + 3))
    local function drive(id, name, row)
        local gun = CreateUnitHPR(id, 'ARMY_1', x + 55, GetSurfaceHeight(x + 55, z + 3), z + 3, 0, 0, 0)
        gun:SetImmobile(true)
        local tank = CreateUnitHPR('uel0201', 'ARMY_2', x + 4, GetSurfaceHeight(x + 4, z + row), z + row, 0, math.pi / 2, 0)
        tank:SetCanTakeDamage(false)
        tank:SetFireState(1)
        IssueMove({ tank }, { x + 106, GetSurfaceHeight(x + 106, z + row), z + row })
        local weapon
        for i = 1, gun:GetWeaponCount() do
            if not weapon and gun:GetWeapon(i):GetBlueprint().ProjectileId then weapon = gun:GetWeapon(i) end
        end
        local n, missed, drove, says = 0, 0, 0, weapon:GetBlueprint().LeadTarget
        local bp, fast = weapon:GetBlueprint(), 0
        local shipped = weapon.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            local shell = shipped(self, bone)
            local began = tank:GetPosition()[1]
            -- A gun that throws slower at what is near goes by where the tank is, not by where
            -- it will be, or the shell would stay up too long or too short.
            if bp.MuzzleVelocityReduceDistance then
                local vx, vy, vz = shell:GetVelocity()
                local at, box = gun:GetPosition(bone), tank:GetCollisionExtents()
                local range = VDist3(at, { (box.Min[1] + box.Max[1]) / 2, (box.Min[2] + box.Max[2]) / 2,
                    (box.Min[3] + box.Max[3]) / 2 })
                local want = bp.MuzzleVelocity * math.sqrt(math.min(1, range / bp.MuzzleVelocityReduceDistance))
                fast = math.max(fast, math.abs(math.sqrt(vx * vx + vy * vy + vz * vz) * 10 / want - 1))
            end
            local impact = shell.OnImpact
            shell.OnImpact = function(shot, kind, what)
                if not tank:BeenDestroyed() then
                    n = n + 1
                    missed = missed + math.abs(shot:GetPosition()[1] - tank:GetPosition()[1])
                    drove = drove + tank:GetPosition()[1] - began
                end
                return impact(shot, kind, what)
            end
            return shell
        end
        for _ = 1, 400 do
            WaitTicks(1)
            if tank:GetPosition()[1] > x + 80 then break end
        end
        weapon:SetEnabled(false)
        WaitTicks(70)
        gate.row(says == nil and n > 1, name .. ', whose blueprint does not say, fired ' .. n .. ' shells')
        gate.row(missed < drove / 3, 'they came down ' .. missed / math.max(n, 1) .. ' from the tank, which drove '
            .. drove / math.max(n, 1) .. ' meanwhile')
        if bp.MuzzleVelocityReduceDistance then
            gate.row(fast < 0.03, 'and left at the speed for the distance the tank was at, but for ' .. fast * 100 .. ' percent')
        end
        gun:Destroy()
        tank:Destroy()
        WaitTicks(5)
    end
    -- A gun fires at what its army knows of, and this is beyond its sight.
    CreateUnitHPR('ueb3101', 'ARMY_1', x + 100, GetSurfaceHeight(x + 100, z + 3), z + 3, 0, 0, 0)
    drive('uel0201', 'a tank', 17)
    drive('ueb2101', 'a point defence', 25)
    drive('ual0103', 'high-arc artillery, Aeon', 25)
    drive('xsl0103', 'high-arc artillery, Seraphim', 25)
    gate.done()
end)
