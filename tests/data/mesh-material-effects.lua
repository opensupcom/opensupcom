-- For the picture of the materials: meshes of the game, far enough apart that one cannot hide
-- another. On the land of SCMP_009 round (160,584).
local x = 160
local z = 584
local y = GetSurfaceHeight(x, z) + 20
local host = CreateUnit('uel0001', 1, x, y, z, 0, 0, 0)

__osc278_nuke = host:CreateProjectile(
    '/effects/entities/UEFNukeEffect01/UEFNukeEffect01_proj.bp',
    -14, 0, 0, 0, 0, 1)
__osc278_outer = host:CreateProjectile(
    '/effects/EMPFluxWarhead/EMPFluxWarheadEffect01_proj.bp',
    0, 0, 0, 0, 0, 1)
__osc278_emp = host:CreateProjectile(
    '/effects/EMPFluxWarhead/EMPFluxWarheadEffect03_proj.bp',
    14, 0, 0, 0, 0, 1)

-- A Seraphim factory that is being built, by a real order, so that the scripts give it its
-- mesh. The engineer is beside the place, where nothing lies that it would have to reclaim, and
-- begins at once.
local sx = x + 20
local sz = z - 24
for _, prop in GetReclaimablesInRect(Rect(sx - 4, sz - 4, sx + 4, sz + 4)) or {} do
    if IsProp(prop) then prop:Destroy() end
end
local sy = GetSurfaceHeight(sx, sz) + 20
local eng = CreateUnit('xsl0105', 2, sx - 4, sy, sz - 4, 0, 0, 0)
IssueBuildMobile({eng}, {sx, sy, sz}, 'xsb1101')

-- A commander with the mesh that it has while it arrives. The engine gives it its ordinary one
-- soon after, so this puts the other back again and again.
local acu = CreateUnit('uel0001', 2, x + 30, y, z + 30, 0, 0, 0)
ForkThread(function()
    WaitTicks(14)
    local bp = acu:GetBlueprint()
    if bp and bp.Display and bp.Display.WarpInEffect and
       bp.Display.WarpInEffect.PhaseShieldMesh then
        acu:SetMesh(bp.Display.WarpInEffect.PhaseShieldMesh, true)
    end
end)
