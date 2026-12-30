-- Without what the camera still lacks an error ends the beat that asks for it, and with it the
-- talk that the mission waits for. Here it does nothing instead.
for _, name in { 'UseGameClock', 'UseSystemClock', 'TrackEntities', 'Spin', 'NoseCam', 'SetAccMode',
                 'EnableEaseInOut', 'DisableEaseInOut' } do
    if not rawget(moho.camera_methods, name) then
        rawset(moho.camera_methods, name, function() end)
    end
end
