-- A match against one AI on Seton's Clutch, without the lobby.
ForkThread(function()
    WaitSeconds(2.0)
    LOG('Auto-skirmish: launching with 1 human + 1 AI...')
    local map = '/maps/SCMP_009/SCMP_009_scenario.lua'
    LaunchSinglePlayerSession({
        ScenarioFile = map,
        GameOptions = {ScenarioFile = map},
        PlayerOptions = {
            [1] = {Human = true, PlayerName = 'Player', Faction = 1, Team = 1, StartSpot = 1},
            [2] = {Human = false, PlayerName = 'AI: Adaptive', AIPersonality = 'adaptive', Faction = 2, Team = 2,
                StartSpot = 2},
        },
    })
end)
