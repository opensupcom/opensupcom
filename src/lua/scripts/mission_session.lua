-- What the menu gives LaunchSinglePlayerSession for a map of the campaign, without the menu: the
-- Launch button of a briefing (operationbriefing.lua), or that of the tutorial (main.lua).
return function(file, difficulty, faction)
    local scenario = import('/lua/ui/maputil.lua').LoadScenario(file)
    if not scenario then error('there is no map ' .. file) end
    local setup = import('/lua/SinglePlayerLaunch.lua').SetupCampaignSession
    if string.lower(file) == '/maps/x1ca_tut/x1ca_tut_scenario.lua' then
        return setup(scenario, difficulty, nil, nil, true)
    end
    local campaign = import('/lua/factions.lua').Factions[faction].Key
    return setup(scenario, difficulty, faction,
        { opKey = scenario.name, campaignID = campaign, difficulty = difficulty }, false)
end
