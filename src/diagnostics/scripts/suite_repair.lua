-- An engineer and a building with one point of health beside it, __bb_reng and __bb_rtarget. The
-- engineer gets the order `order`, IssueRepair or IssueGuard. __bb_rstart and __bb_rstop count its
-- OnStartBuild and OnStopBuild, and __bb_rstop_live says whether the building was still there at
-- the last OnStopBuild. Returns the engineer's number.
return function(engineer, structure, x, z, order)
    local builder = CreateUnit(engineer, 1, x, GetSurfaceHeight(x, z), z)
    local target = CreateUnit(structure, 1, x + 3, GetSurfaceHeight(x + 3, z), z)
    target:SetHealth(target, 1)
    __bb_reng, __bb_rtarget = builder, target
    __bb_rstart, __bb_rstop, __bb_rstop_live = 0, 0, false

    local started, stopped = builder.OnStartBuild, builder.OnStopBuild
    builder.OnStartBuild = function(self, built, how)
        __bb_rstart = __bb_rstart + 1
        return started(self, built, how)
    end
    builder.OnStopBuild = function(self, built, how)
        __bb_rstop = __bb_rstop + 1
        __bb_rstop_live = built == target and pcall(built.GetEntityId, built)
        return stopped(self, built, how)
    end
    rawget(_G, order)({builder}, target)
    return builder:GetEntityId()
end
