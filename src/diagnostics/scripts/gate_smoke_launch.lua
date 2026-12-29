-- Launches a match of one player against one AI, as the lobby does.
return function(scenario, personality)
    local class = {}
    for name, method in moho.lobby_methods do class[name] = method end
    local lobby = InternalCreateLobby(class, 'UDP', 6112, 16, 'Full Smoke Host')
    lobby:LaunchGame({
        GameOptions = { ScenarioFile = scenario },
        PlayerOptions = {
            { Human = true, PlayerName = 'Player', Faction = 1, Team = 1, StartSpot = 1 },
            { Human = false, PlayerName = 'AI', AIPersonality = personality, Faction = 2, Team = 2, StartSpot = 2 },
        },
    })
end
