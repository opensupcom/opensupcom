-- For tools/check_match_thread.py, as OSC_STAGE_UI_LUA: matches come and go while beats are calculated. `osc_stage_run`
-- counts how often this file has run. With SHORT = true before it the commander lives.
local MAP = '/maps/SCMP_038/SCMP_038_scenario.lua'

local function player(human, name, team, place)
    return {Human = human, PlayerName = name, AIPersonality = not human and 'adaptive' or '', Faction = 1,
        Team = team, StartSpot = place, PlayerColor = place, ArmyColor = place}
end

local function launch()
    LaunchSinglePlayerSession({ScenarioFile = MAP, GameOptions = {ScenarioFile = MAP, Victory = 'demoralization',
        CheatsEnabled = 'true', UnitCap = '500'},
        PlayerOptions = {player(true, 'One', 2, 1), player(false, 'Two', 3, 2), player(false, 'Three', 3, 3)}})
end

local function say(what) LOG('[comes and goes] ' .. what .. ', paused ' .. tostring(SessionIsPaused())) end

local steps = {
    launch,
    function() -- two orders and another army, all between two beats
        UISelectionByCategory('COMMAND', false, false, false, false)
        IssueCommand('UNITCOMMAND_Stop')
        SetFocusArmy(2)
        SetFocusArmy(1)
        say('orders')
    end,
    function() SessionRequestPause() say('pause') end,
    function() SessionResume() say('no pause') end,
    function() say('restart') RestartSession() end,
    function() -- the player's commander dies, and the match ends by the scripts' own rule
        say('dies')
        if rawget(_G, 'SHORT') then return end
        UISelectionByCategory('COMMAND', false, false, false, false)
        SimCallback({Func = 'ToggleSelfDestruct', Args = {units = {GetSelectedUnits()[1]:GetEntityId()}, owner = 1}}, true)
    end,
    function() say('leaves') ExitGame() end,
    launch,
    function() say('ends') SessionEndGame() end,
    function() say('leaves') ExitGame() end,
    launch,
    function() say('closes') osc_stage_close = true end,
}
steps[osc_stage_run]()
