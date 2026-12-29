-- What GetUnitCommandFromCommandCap makes of the orders panel's names.
local expected = {
    RULEUCC_Stop = 'Stop',
    RULEUCC_Move = 'Move',
    RULEUCC_Dive = 'Dive',
    RULEUCC_Reclaim = 'Reclaim',
    -- These are not only the name without its prefix.
    RULEUCC_Overcharge = 'OverCharge',
    RULEUCC_SiloBuildNuke = 'BuildSiloNuke',
    RULEUCC_SiloBuildTactical = 'BuildSiloTactical',
}
for cap, command in expected do
    local got = GetUnitCommandFromCommandCap(cap)
    assert(got == command, cap .. ' has to give ' .. command .. ', not ' .. tostring(got))
end
