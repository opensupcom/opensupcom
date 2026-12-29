-- A kennel beside the commander. Once it has its pod that is killed, and the kennel has to build it
-- again; for that its script reads the pod's blueprint by brain:GetUnitBlueprint. __kennel_na says
-- that the game has no kennel, __kennel_failed that there was no pod or no new one.
ForkThread(function()
    WaitTicks(5)
    local acu = GetEntityById(1)
    if not acu then
        LOG('KENNEL TEST FAILED: no entity #1')
        return
    end
    local pos = acu:GetPosition()
    local kennel = CreateUnit('xeb0104', 1, pos[1] + 25, pos[2], pos[3], 0, 0, 0)
    if not kennel then
        LOG('KENNEL TEST: xeb0104 not in this corpus — not applicable')
        rawset(_G, '__kennel_na', true)
        return
    end
    LOG('KENNEL TEST: kennel #' .. kennel:GetEntityId() .. ' created')

    WaitTicks(60)
    local pod = kennel.PodData and kennel.PodData.PodOne
    if not pod or not pod.PodHandle then
        LOG('KENNEL TEST FAILED: InitializeTower created no pod')
        rawset(_G, '__kennel_failed', true)
        return
    end
    LOG('KENNEL TEST: pod #' .. pod.PodHandle:GetEntityId() ..
        ' spawned, killing it')
    pod.PodHandle:Kill()

    -- 1000 energy at 4 a tick are 250 ticks, and as many more to be safe.
    WaitTicks(500)
    local pd = kennel.PodData and kennel.PodData.PodOne
    local ph = pd and pd.PodHandle
    LOG('KENNEL TEST: after rebuild Rebuilding=' ..
        tostring(kennel.Rebuilding) .. ' Active=' ..
        tostring(pd and pd.Active) .. ' pod=' ..
        tostring(ph and ph:GetEntityId()) .. ' podDead=' ..
        tostring(ph and ph.Dead))
    if not (ph and not ph.Dead and pd and pd.Active) then
        LOG('KENNEL TEST FAILED: pod not rebuilt after death')
        rawset(_G, '__kennel_failed', true)
        return
    end
    LOG('KENNEL TEST: pod rebuilt successfully')
end)
