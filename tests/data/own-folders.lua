-- An evening of a player, as OSC_STAGE_UI_LUA for tools/check_own_folders.py: an option, a match from the menu, its
-- score, its replay to the end, and out. It runs every ten frames. The step that it is at stands in the front-end
-- data, because nothing else of the interface outlives the start of a match.
local at = GetFrontEndData('osc_step') or 1
local waited = GetFrontEndData('osc_waited') or 0 -- so many runs since the last step

local function after(runs) return function() return waited >= runs end end
local function player(human, place)
    return {Human = human, PlayerName = human and 'One' or 'Two', AIPersonality = not human and 'adaptive' or '',
        Faction = 1, Team = 1, StartSpot = place, PlayerColor = place, ArmyColor = place}
end

local steps = {
    {'changes an option', after(1), function()
        SetPreference('osc_own_folders', 'mine')
        SavePreferences()
    end},
    {'begins a match', after(1), function()
        local map = '/maps/SCMP_038/SCMP_038_scenario.lua'
        LaunchSinglePlayerSession({ScenarioFile = map, GameOptions = {ScenarioFile = map, Victory = 'sandbox',
            CheatsEnabled = 'false', UnitCap = '500', GameSpeed = 'normal', Share = 'ShareUntilDeath'},
            PlayerOptions = {player(true, 1), player(false, 2)}})
    end},
    {'ends it', function() return SessionIsActive() and WorldIsPlaying() and waited > 30 and GameTick() >= 100 end,
        function() import('/lua/ui/game/tabs.lua').EndGame() end},
    {'leaves the score', after(40), function() osc_stage_click = 'Continue' end},
    {'watches it', function() return not SessionIsActive() and waited > 25 end, function()
        local list = GetSpecialFiles('Replay')
        for profile, names in list.files do
            LaunchReplaySession(list.directory .. profile .. '/' .. names[1] .. '.' .. list.extension)
        end
    end},
    {'to its end', function() return SessionIsActive() and SessionIsReplay() and SessionIsGameOver() end,
        function() ExitApplication() end},
}

local step = steps[at]
if not step or waited > 400 then return end
if waited == 400 then LOG('[own folders] STUCK before "' .. step[1] .. '"') ExitApplication() end
SetFrontEndData('osc_waited', waited + 1)
if step[2]() then
    LOG('[own folders] ' .. at .. ' ' .. step[1])
    SetFrontEndData('osc_step', at + 1)
    SetFrontEndData('osc_waited', 0)
    if not steps[at + 1] then LOG('[own folders] done') end
    step[3]()
end
