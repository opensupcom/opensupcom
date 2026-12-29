-- Makes the root frame one of the game's own class, with lazy variables of the lazyvar.lua that the
-- scripts import now: what is laid out from the frame has to hear that the window has another size.
local frame = GetFrame(0)
if not frame then
    error('no root frame to class')
end
setmetatable(frame, import('/lua/maui/frame.lua').Frame)
local Create = import('/lua/lazyvar.lua').Create
local width, height = frame.Width(), frame.Height()
for _, name in ipairs({'Left', 'Top', 'Right', 'Bottom', 'Width', 'Height', 'Depth'}) do
    frame[name] = Create(0)
end
-- As ResetLayout in control.lua.
frame.Right:Set(function() return frame.Left() + frame.Width() end)
frame.Bottom:Set(function() return frame.Top() + frame.Height() end)
frame.Width:Set(width)
frame.Height:Set(height)
