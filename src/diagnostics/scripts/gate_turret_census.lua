-- Counts the weapons of all blueprints: all, those with a turret, and of these the ones that name all three
-- bones, the ones with a FiringTolerance and the ones with two manipulators. Then the units with a turret.
local total, turreted, bones, tolerance, dual = 0, 0, 0, 0, 0
local units = {}
for id, bp in __blueprints do
    if bp.Weapon then
        local any = false
        for _, w in bp.Weapon do
            total = total + 1
            if w.Turreted == true then
                any = true
                turreted = turreted + 1
                if w.TurretBoneYaw and w.TurretBonePitch and w.TurretBoneMuzzle then bones = bones + 1 end
                if w.FiringTolerance then tolerance = tolerance + 1 end
                if w.TurretDualManipulators then dual = dual + 1 end
            end
        end
        if any then table.insert(units, id) end
    end
end
return total, turreted, bones, tolerance, dual, table.concat(units, ';')
