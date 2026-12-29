-- What the shipped scripts read of a unit's blueprint without asking whether it is there. Returns how many
-- are missing in all blueprints together, and which is the first.
-- The field, its type, and who reads it
local wanted = {
    {'Transport',                   'table',  'Unit.lua:3511 GetTransportClass'},
    {'Display.MovementEffects',     'table',  'Unit.lua:2470 CreateMovementEffects'},
    {'Display.IdleEffects',         'table',  'Unit.lua:2462 CreateIdleEffects'},
    {'Display.LayerChangeEffects',  'table',  'Unit.lua:2499 CreateLayerChangeEffects'},
    {'Display.MotionChangeEffects', 'table',  'Unit.lua:2508 CreateMotionChangeEffects'},
    {'Display.IconName',            'string', 'gamecommon.lua:17 GetUnitIconFileNames'},
    {'Intel',                       'table',  'Unit.lua:183 OnCreate'},
    {'Defense.Shield',              'table',  'Unit.lua OnStopBeingBuilt'},
    {'General.UpgradesFrom',        'string', 'construction.lua build click'},
    {'General.UpgradesTo',          'string', 'construction.lua build click'},
    {'General.UpgradesFromBase',    'string', 'construction.lua build click'},
}
local bad, example = 0, nil
for id, bp in __blueprints do
    if type(bp) == 'table' and bp.Physics and bp.Physics.MotionType then
        for _, field in wanted do
            local value = bp
            for key in string.gfind(field[1], '[^.]+') do
                value = type(value) == 'table' and value[key] or nil
            end
            if type(value) ~= field[2] then
                bad = bad + 1
                example = example or id .. '.' .. field[1] .. ' (' .. type(value) .. ', want ' .. field[2] ..
                    ') read by ' .. field[3]
            end
        end
    end
end
return bad, example
