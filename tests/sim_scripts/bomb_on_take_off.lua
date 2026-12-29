-- A bomber that is still climbing from where it was parked may bomb what is beside it: the
-- original asks for a quarter of its speed in any direction (exe 0x006db82f). But its weapons
-- look before the bodies move, so they know of an attack run one tick later, and by then it
-- flies forward. FAF's script divides by that speed, so it must not be 0.
local TYPES = { 'xsa0402', 'uea0304', 'uaa0103' }
gate.want = 2 * table.getn(TYPES)
gate.ticks = 6000

ForkThread(function()
    WaitTicks(1)
    for i, id in TYPES do
        local x, z
        for tz = 80, 900, 20 do
            for tx = 80, 900, 20 do
                if not x and table.getn(GetUnitsInRect(Rect(tx - 60, tz - 60, tx + 60, tz + 60)) or {}) == 0 then x, z = tx, tz end
            end
        end
        FlattenMapRect(x - 50, z - 50, 100, 100, 30)
        WaitTicks(5)
        local u = CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
        local gun
        for w = 1, u:GetWeaponCount() do
            if u:GetWeapon(w):GetBlueprint().NeedToComputeBombDrop then gun = u:GetWeapon(w) end
        end
        local bomb, over, down
        local make = gun.CreateProjectileAtMuzzle
        gun.CreateProjectileAtMuzzle = function(self, muzzle)
            local vx, _, vz = u:GetVelocity()
            local new = make(self, muzzle)
            if new and not bomb then
                bomb, over = new, math.sqrt(vx * vx + vz * vz) * 10
            end
            return new
        end
        -- As soon as it is quick enough it is sent against a place right ahead.
        local quick = false
        for _ = 1, 100 do
            WaitTicks(1)
            local vx, vy, vz = u:GetVelocity()
            quick = math.sqrt(vx * vx + vy * vy + vz * vz) * 10 > u:GetBlueprint().Air.MaxAirspeed * 0.26
            if quick then break end
        end
        local ahead = gun:GetBlueprint().BombDropThreshold * 0.75
        IssueAttack({ u }, Vector(x, GetSurfaceHeight(x, z + ahead), z + ahead))
        for _ = 1, 700 do
            WaitTicks(1)
            if bomb then
                if bomb:BeenDestroyed() then break end
                local at = bomb:GetPosition()
                down = at[2] - GetSurfaceHeight(at[1], at[3])
            end
        end
        gate.row(quick and bomb and over > 0.01, id .. ' lets its first bomb go at ' .. tostring(over) .. ' over the ground')
        gate.row(down and down < 3, 'and it comes down: last seen ' .. tostring(down) .. ' above the ground')
        u:Destroy()
        WaitTicks(5)
    end
    gate.done()
end)
