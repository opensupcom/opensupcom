-- What gate_watch_cargo has noted.
local text = {}
for i, entry in {
    {'flagCargoCalls', 'flag'}, {'cargoFlagged', 'flagged'}, {'onImpactCalls', 'impact'},
    {'killCrashedCargoCalls', 'kcc'}, {'cargoOnKilledCalls', 'cgKilled'}, {'cargoKillCalls', 'cgKill'},
    {'cargoKillInstigator', 'cgKillInst'}, {'disableUnitIntel', 'intel'}, {'forkThreadCalls', 'fork'},
    {'forkReturned', 'forkRet'}, {'deathThread', 'dt'}, {'shallSink', 'sink'}, {'destroyUnit', 'du'},
    {'destroy', 'destroy'}, {'cargoIsCOMMAND', 'isCmd'}, {'flagCargoRaised', 'err'},
    {'cargoOnKilledRAISED', 'cgErr'},
} do
    text[i] = entry[1] .. '=' .. tostring(__osc_cx[entry[2]])
end
return table.concat(text, ' ')
