-- Somebody plays a match (PART 'play'), finds it in the menu another day and watches it (PART 'watch'): the interface's half of
-- tools/check_replay_menu.py, as OSC_STAGE_UI_LUA. It runs every ten frames. Nothing of the interface's state outlives the
-- start of a match but its front-end data, so the step that it is at stands there. What is on the screen goes into the log,
-- where the test reads it.
local at = GetFrontEndData('osc_step') or 1
local waited = GetFrontEndData('osc_waited') or 0 -- so many runs since the last step

local function say(text) LOG('[watcher] ' .. text) end
local function click(what) osc_stage_click = what end -- on a text, or at a place
local function look(name) osc_stage_texts = name end
local function type_over(text) osc_stage_keys = string.rep('\b\127', 40) .. text end
local function speed(steps) ConExecute('WLD_GameSpeed ' .. steps) end
local function after(runs) return function() return waited >= runs end end
local function playing() return SessionIsActive() and WorldIsPlaying() end
local function in_menu() return not SessionIsActive() and waited > 25 end

-- The window with the list, which no module keeps.
if not rawget(_G, 'osc_hooked') then
    osc_hooked = true
    local FilePicker = import('/lua/ui/controls/filepicker.lua').FilePicker
    local init = FilePicker.__init
    FilePicker.__init = function(self, ...)
        osc_picker = self
        init(self, unpack(arg))
    end
end

-- The panels are there some seconds after the match has begun.
local function ready() return playing() and waited > 30 and import('/lua/ui/game/score.lua').controls.armyLines end
local function line(army)
    for _, one in import('/lua/ui/game/score.lua').controls.armyLines do
        if one.armyID == army then return one end
    end
end
local function on(control, across)
    return {control.Left() + (across or 0.5) * (control.Right() - control.Left()), (control.Top() + control.Bottom()) / 2}
end
local function select(category)
    UISelectionByCategory(category, false, false, false, false)
    return GetSelectedUnits() or {}
end
local function state(what)
    say(what .. ': tick ' .. GameTick() .. ', speed ' .. GetGameSpeed() .. ', army ' .. GetFocusArmy() .. ', replay '
        .. tostring(SessionIsReplay()) .. ', paused ' .. tostring(SessionIsPaused()) .. ', over ' .. tostring(SessionIsGameOver())
        .. ', again ' .. tostring(SessionIsActive() and SessionCanRestart()))
end

-- A click so many ogrids beside the commander, when an order waits for it.
local function order(mode, name, right, down)
    local commander = select('COMMAND')[1]
    if not commander then return say('there is no commander') end
    import('/lua/ui/game/commandmode.lua').StartCommandMode(mode, {name = name})
    UIZoomTo({commander}, 0)
    local frame = GetFrame(0)
    local ogrid = frame.Width() / GetCamera('WorldCamera'):SaveSettings().Zoom
    click({frame.Width() / 2 + right * ogrid, frame.Height() / 2 + down * ogrid})
end
-- Everything else that the interface can send.
local function meddle()
    local units = select('ALLUNITS')
    say('has ' .. table.getn(units) .. ' units in hand')
    if not units[1] then return end
    IssueCommand('UNITCOMMAND_Stop')
    IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 3)
    SetPaused(units, true)
    SetFireState(units, 'HoldFire')
    for _, unit in units do
        unit:ProcessInfo('SetRepeatQueue', 'true')
        unit:SetCustomName('mine')
    end
    SimCallback({Func = 'GiveUnitsToPlayer', Args = {From = GetFocusArmy(), To = 2}}, true)
    SimCallback({Func = 'ToggleSelfDestruct', Args = {units = {units[1]:GetEntityId()}, owner = GetFocusArmy()}}, true)
    import('/lua/ui/game/ping.lua').DoPing('alert')
    SessionSendChatMessage({Chat = true, to = 'all', text = 'hello'})
end

local steps = {}
local function add(list) for _, one in list do table.insert(steps, one) end end

local function open_list()
    -- The original has it among the extras, FAF in the first menu.
    if not FAF then add({{'opens the extras', after(20), function() click('Extras') end}}) end
    add({
        {'opens the replays', after(20), function() osc_picker = nil click('Replay') end},
        {'sees the list', function() return rawget(_G, 'osc_picker') and waited > 15 end, function() look('list') end},
    })
end
local function play(name)
    add({
        {'takes ' .. name, after(3), function() click(name) end},
        {'plays it', after(3), function() click('Ok') end},
    })
end
local function refused(name)
    play(name)
    add({
        {'reads why not', after(6), function() look('refused ' .. name) end},
        {'has read it', after(1), function() click('Ok') end},
        {'has the list again', after(6), function() look('after ' .. name) end},
    })
end
local function leave()
    add({
        {'opens the menu', after(3), function() import('/lua/ui/game/tabs.lua').ToggleTab('main') end},
        {'ends the replay', after(10), function() look('replay menu') click('End Replay') end},
        {'is sure', after(6), function() click('Yes') end},
        {'leaves the score', function() return not SessionIsActive() or waited > 40 end,
            function() if SessionIsActive() then look('score') click('Continue') end end},
        {'is in the menu', in_menu, function() end},
    })
end

local function player(human, name, team, place)
    return {Human = human, PlayerName = name, AIPersonality = not human and 'adaptive' or '', Faction = 1,
        Team = team, StartSpot = place, PlayerColor = place, ArmyColor = place}
end

if PART == 'play' then
    add({
        {'begins a match', after(1), function()
            local map = '/maps/SCMP_038/SCMP_038_scenario.lua'
            LaunchSinglePlayerSession({ScenarioFile = map, GameOptions = {ScenarioFile = map, Victory = 'sandbox',
                CheatsEnabled = 'false', UnitCap = '500', GameSpeed = 'normal', Share = 'ShareUntilDeath'},
                PlayerOptions = {player(true, 'One', 2, 1), player(false, 'Two', 2, 2), player(false, 'Three', 3, 3)}})
        end},
        {'builds', ready, function() order('build', 'ueb0101', -10, 0) end},
        {'builds more', after(6), function() order('build', 'ueb1101', 6, 4) end},
        {'asks for another army', after(6), function() click(on(line(3))) end},
        {'and another speed', after(6), function() speed(5) end},
        {'has neither', after(3), function() state('played') look('played') end},
        {'pauses', after(1), function() click(on(import('/lua/ui/game/tabs.lua').controls.tabs[3])) end},
        {'reads it', after(6), function() state('pause') look('pause') end},
        {'waits', after(30), function() state('pause') click(on(import('/lua/ui/game/tabs.lua').controls.tabs[3])) end},
        {'goes on', after(6), function() state('no pause') look('no pause') end},
        {'ends the match', function() return GameTick() >= 300 end, function() import('/lua/ui/game/tabs.lua').EndGame() end},
        {'reads the score', after(40), function() state('left') look('left') end},
    })
    if FAF then
        add({
            {'takes the name in our box', after(1), function() click(MAP_AND_DAY) end},
            {'thinks better of it', after(2), function() osc_stage_keys = '\27' end},
            {'and is still there', after(6), function() look('escape') click(MAP_AND_DAY) end},
            {'types the name of the last one', after(2), function() type_over('LastGame\n') end},
            {'which is there', after(2), function() look('taken') osc_stage_keys = '\n' end},
            {'reads why not', after(2), function() look('protected') end},
            {'types another name', after(1), function() type_over('Mi/ne\n') end},
            {'has saved it', after(2), function() look('saved') osc_stage_keys = '\n' end},
            {'and Enter leaves the score', in_menu, function() end},
        })
    else
        add({
            {'saves it', after(1), function() click('Save Replay') end},
            {'under the name of the last one', function() return rawget(_G, 'osc_picker') and waited > 10 end,
                function() osc_picker._filenameEdit:SetText('LastGame') end},
            {'which is there', after(2), function() click('Ok') end},
            {'but wants to', after(4), function() click('Yes') end},
            {'reads why not', after(6), function() look('protected') click('Ok') end},
            {'saves it', after(6), function() click('Save Replay') end},
            {'under another name', function() return rawget(_G, 'osc_picker') and waited > 10 end,
                function() osc_picker._filenameEdit:SetText('Mine') end},
            {'now', after(2), function() click('Ok') end},
        })
    end
    add({{'leaves', after(10), function() ExitApplication() end}})
end

if PART == 'watch' then
    open_list()
    refused('Broken')
    refused('Other')
    refused('Lost map')
    add({
        {'takes Old', after(3), function() click('Old') end},
        {'deletes it', after(3), function() click('Delete') end},
        {'is sure', after(6), function() click('Yes') end},
        {'has one less', after(6), function() look('deleted') end},
    })
    play('LastGame')
    add({
        {'watches', ready, function() state('begin') look('begin') end},
        {'looks at army 2', after(1), function() click(on(line(2))) end},
        {'sees it', after(6), function() state('army 2') look('army 2') end},
        {'looks at all', after(1), function() click('Observer') end},
        {'moves the slider', after(6), function() state('all') click(on(line(0).speedSlider, 0.8)) end},
        {'stops', after(6), function() state('faster') import('/lua/ui/game/tabs.lua').TogglePause() end},
        {'stands', after(3), function() state('paused') look('paused') end},
        {'still', after(6), function() state('paused') import('/lua/ui/game/tabs.lua').TogglePause() end},
        {'goes on', after(3), function() state('on') import('/lua/ui/game/tabs.lua').ToggleTab('main') end},
        {'begins again', after(10), function() click('Restart Replay') end},
        {'is sure', after(6), function() click('Yes') end},
        {'watches once more', ready, function() state('again') end},
    })
    leave()
    open_list()
    play('Mine')
    add({
        {'looks at army 1', ready, function() click(on(line(1))) end},
        {'orders a move', after(4), function() state('army 1') order('order', 'RULEUCC_Move', 6, 4) end},
        {'orders a building', after(4), function() order('build', 'ueb1101', -7, 4) end},
        {'orders everything', after(4), meddle},
        {'and goes on at full speed', after(12), function() click('Observer') speed(99) state('fast') end},
        {'is fast', after(6), function() state('fast') end},
        {'to the end', function() return SessionIsGameOver() end, function() state('end') look('end') end},
        {'where it stays', after(12), function() state('end') look('stays') SessionResume() end},
        {'also after that', after(12), function() state('end') import('/lua/ui/game/tabs.lua').ToggleTab('main') end},
        {'opens the list from there', after(10), function() rawset(_G, 'osc_picker', nil) click('Load Replay') end},
        {'sees it', function() return rawget(_G, 'osc_picker') and waited > 15 end, function() end},
    })
    play('Parts')
    add({
        {'plays it at full speed', ready, function() speed(99) end},
        {'until it stops', function() return SessionIsPaused() and waited > 6 end, function() state('parted') look('parted') end},
        {'has read why', after(1), function() click('Ok') end},
        {'and still looks round', after(6), function() state('parted') look('looks round') click(on(line(2))) end},
        {'at one of them', after(6), function() state('parted') ExitApplication() end},
    })
end

local step = steps[at]
if not step or waited > 400 then return end
if waited == 400 then say('STUCK before "' .. step[1] .. '"') look('stuck') end
SetFrontEndData('osc_waited', waited + 1)
if step[2]() then
    say(at .. ' ' .. step[1])
    SetFrontEndData('osc_step', at + 1)
    SetFrontEndData('osc_waited', 0)
    if not steps[at + 1] then say('done') end
    step[3]()
end
