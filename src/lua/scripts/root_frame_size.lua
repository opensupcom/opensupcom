-- The size of the root frame until the window has told its own.
return function(width, height)
    local frame = GetFrame(0)
    if frame then
        frame.Width:Set(width)
        frame.Height:Set(height)
        frame.Left:Set(0)
        frame.Top:Set(0)
        frame.Right:Set(width)
        frame.Bottom:Set(height)
    end
end
