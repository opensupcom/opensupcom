-- A control with the keyboard's focus that leaves the numbers of the last key in __kg_raw and __kg_code.
rawset(_G, '__kg_raw', -1)
rawset(_G, '__kg_code', -1)
local control = setmetatable({}, {__index = moho.control_methods})
InternalCreateGroup(control, GetFrame(0))
control.Left:Set(0)
control.Top:Set(0)
control.Width:Set(10)
control.Height:Set(10)
control.Depth:Set(2400001)
control.HandleEvent = function(self, event)
    if event.Type == 'KeyDown' then
        rawset(_G, '__kg_raw', event.RawKeyCode)
        rawset(_G, '__kg_code', event.KeyCode)
    end
    return true
end
control:AcquireKeyboardFocus(false)
rawset(_G, '__kg_ctl', control)
