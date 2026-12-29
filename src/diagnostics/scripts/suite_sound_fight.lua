-- Six tanks each of the second and the third army face to face, in __osc_fight.
__osc_fight = {}
for i = 0, 5 do
    local x = 500 + i * 4
    table.insert(__osc_fight, CreateUnitHPR('uel0201', 2, x, GetSurfaceHeight(x, 506), 506, 0, 0, 0))
    table.insert(__osc_fight, CreateUnitHPR('url0107', 3, x, GetSurfaceHeight(x, 520), 520, 0, 0, 0))
end
