-- What the lobby hands over for a match of one player against one AI on a map with more places.
return {
    ScenarioFile = '/maps/SCMP_009/SCMP_009_scenario.lua',
    GameOptions = {
        ScenarioFile = '/maps/SCMP_009/SCMP_009_scenario.lua',
    },
    PlayerOptions = {
        { Human = true, PlayerName = 'Player', Faction = 1, Team = 1, StartSpot = 1 },
        { Human = false, PlayerName = 'AI', AIPersonality = 'adaptive', Faction = 1, Team = 2, StartSpot = 2 },
    },
}
