-- What a player does in the match of tools/check_replay.py, as OSC_STAGE_UI_LUA: the global `osc_stage_run` counts how often
-- this file has run. Everything goes the way of a mouse click or of the game's own interface.
local CommandMode = import('/lua/ui/game/commandmode.lua')
local MAP = '/maps/SCMP_038/SCMP_038_scenario.lua'

local function mine(category)
    UISelectionByCategory(category, false, false, false, false)
    return GetSelectedUnits() or {}
end

-- A click so many ogrids beside the unit. Not far up or down, for there are the panels.
local function click(unit, right, down)
    UIZoomTo({unit}, 0)
    local frame = GetFrame(0)
    local ogrid = frame.Width() / GetCamera('WorldCamera'):SaveSettings().Zoom
    osc_stage_click = {frame.Width() / 2 + right * ogrid, frame.Height() / 2 + down * ogrid}
end

local function build(blueprint, right, down)
    local commander = mine('COMMAND')
    if not commander[1] then return end
    CommandMode.StartCommandMode('build', {name = blueprint})
    click(commander[1], right, down)
end

local function order(name, right, down)
    local tanks = mine('TANK')
    if not tanks[1] then return end
    CommandMode.StartCommandMode('order', {name = name})
    click(tanks[1], right, down)
end

local function step(n)
    local every = function(so_many, at) return math.mod(n, so_many) == (at or 0) end
    local me = GetFocusArmy()

    local factory = mine('FACTORY')
    if factory[1] then
        if every(4, 1) then
            IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0201', 5)
            IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 1)
        end
        SetPaused(factory, every(6))
        SetCurrentFactoryForQueueDisplay(factory[1])
        if every(5, 2) then IncreaseBuildCountInQueue(1, 3) end
        if every(5, 4) then DecreaseBuildCountInQueue(1, 1) end
        factory[1]:ProcessInfo('SetRepeatQueue', every(2) and 'true' or 'false')
    end

    local tanks = mine('TANK')
    if tanks[1] then
        SetFireState(tanks, ({'HoldFire', 'ReturnFire', 'HoldGround'})[math.mod(n, 3) + 1])
        if every(9) then IssueCommand('UNITCOMMAND_Stop') end
    end
    if every(7) and tanks[3] then
        SelectUnits({tanks[1]})
        SimCallback({Func = 'GiveUnitsToPlayer', Args = {From = me, To = 2}}, true)
        SelectUnits({tanks[2]})
        SimCallback({Func = 'ToggleSelfDestruct', Args = {units = {tanks[2]:GetEntityId()}, owner = me}}, true)
        if exists('/lua/sim/tasks/GiveTask.lua') then
            SelectUnits({tanks[3]})
            IssueCommand('UNITCOMMAND_Script', {TaskName = 'GiveTask', To = 2}, false)
        end
    end

    local commander = mine('COMMAND')
    if commander[1] then commander[1]:SetCustomName('step ' .. n) end
    if commander[1] and n == 40 then
        IssueCommand('UNITCOMMAND_Script', {TaskName = 'EnhanceTask', Enhancement = 'AdvancedEngineering'}, true)
    end

    if every(8) then
        import('/lua/ui/game/ping.lua').DoPing('alert')
        SimCallback({Func = 'GiveResourcesToPlayer',
            Args = {From = me, To = 2, Mass = 0.1, Energy = 0.1, Sender = 'One', Msg = {to = 'allies', text = '\195\165'}}})
    end
    if every(10) then SelectUnits(nil) end

    -- The army on the screen: another player's, everybody's, and back, with what was ordered still under way.
    if every(11, 6) then
        SetFocusArmy(2)
        WaitFrames(25)
        LOG('[player] army on the screen: ' .. GetFocusArmy())
        SetFocusArmy(-1)
        LOG('[player] army on the screen: ' .. GetFocusArmy())
        WaitFrames(25)
        SetFocusArmy(me)
    end
    if every(20, 5) then
        SessionRequestPause()
        WaitFrames(4)
        if tanks[1] then SelectUnits(tanks) SetFireState(tanks, 'HoldFire') end
        WaitFrames(4)
        SessionResume()
    end
end

if osc_stage_run == 1 then
    local function player(human, name, team, place)
        return {Human = human, PlayerName = name, AIPersonality = not human and 'adaptive' or '', Faction = 1,
            Team = team, StartSpot = place, PlayerColor = place, ArmyColor = place}
    end
    LaunchSinglePlayerSession({ScenarioFile = MAP, GameOptions = {ScenarioFile = MAP, Victory = 'sandbox',
        CheatsEnabled = 'true', UnitCap = '500'}, -- or one could not look at other armies
        PlayerOptions = {player(true, 'One \195\165', 2, 1), player(false, 'Two', 2, 2), player(false, 'Three', 3, 3)}})
elseif osc_stage_run == 2 then
    build('ueb0101', -10, 0)
elseif osc_stage_run == 3 then
    ForkThread(function()
        local n = 0
        while true do
            n = n + 1
            step(n)
            WaitFrames(47)
        end
    end)
elseif osc_stage_run == 4 then
    build('ueb1101', 6, 4)
elseif osc_stage_run == 5 then
    order('RULEUCC_Move', 8, -5)
elseif osc_stage_run == 6 then
    order('RULEUCC_Patrol', -8, -4)
elseif osc_stage_run == 7 then
    build('ueb1105', 7, -3)
end
