-- Lays a control of our own over the whole screen, which notes the buttons of a press.
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
__osc_probe = Bitmap(GetFrame(0))
__osc_probe.Left:Set(0)
__osc_probe.Top:Set(0)
__osc_probe.Width:Set(100000)
__osc_probe.Height:Set(100000)
__osc_probe.Depth:Set(1000000)
__osc_probe_press, __osc_probe_left, __osc_probe_right = false, false, false
__osc_probe.HandleEvent = function(self, event)
    if event.Type == 'ButtonPress' then
        __osc_probe_press = true
        __osc_probe_left = event.Modifiers.Left == true
        __osc_probe_right = event.Modifiers.Right == true
    end
    return true
end
