-- Launches a match of four as the lobby does, with the last colours of the game's table and places that are
-- drawn in pairs. FAF paints civilians that are enemies red, by a script of its own, so they are neutral.
return function(scenario)
    local colors = table.getn(import('/lua/gameColors.lua').GameColors.PlayerColors)
    local players = {}
    for i = 1, 4 do
        players[i] = {
            Human = i == 1, PlayerName = 'P' .. i, AIPersonality = 'adaptive', Faction = i, Team = 1,
            StartSpot = i, PlayerColor = colors + 1 - i, ArmyColor = 1,
        }
    end
    LaunchSinglePlayerSession({
        PlayerOptions = players,
        GameOptions = {
            Victory = 'demoralization', CivilianAlliance = 'neutral', TeamSpawn = 'random_reveal',
            RandomPositionGroups = {{1, 3}, {2, 4}}, ScenarioFile = scenario,
        },
    })
end
