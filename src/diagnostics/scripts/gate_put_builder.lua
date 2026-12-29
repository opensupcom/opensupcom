-- Makes an engineer that counts how often its build stops and fails, and an enemy; both armies have plenty.
return function(engineer, enemy, x, z, enemy_x, enemy_z)
    __osc_eng = CreateUnit(engineer, 1, x, GetSurfaceHeight(x, z), z)
    __osc_enemy = CreateUnit(enemy, 2, enemy_x, GetSurfaceHeight(enemy_x, enemy_z), enemy_z)
    for _, unit in {__osc_eng, __osc_enemy} do
        local brain = unit:GetAIBrain()
        for _, resource in {'MASS', 'ENERGY'} do
            brain:GiveStorage(resource, 1000000)
            brain:GiveResource(resource, 1000000)
        end
    end

    __osc_wr_stop, __osc_wr_failed = 0, 0
    local OnFailedToBuild, OnStopBuild = __osc_eng.OnFailedToBuild, __osc_eng.OnStopBuild
    __osc_eng.OnFailedToBuild = function(self)
        __osc_wr_failed = __osc_wr_failed + 1
        if OnFailedToBuild then OnFailedToBuild(self) end
    end
    __osc_eng.OnStopBuild = function(self, target)
        __osc_wr_stop = __osc_wr_stop + 1
        if OnStopBuild then OnStopBuild(self, target) end
    end
end
