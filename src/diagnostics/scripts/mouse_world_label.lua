-- A label that a script keeps at a place in the world, with Project in its OnFrame.
return function(x, y, z)
    local view = import('/lua/ui/game/worldview.lua').viewLeft
    local label = import('/lua/maui/bitmap.lua').Bitmap(view)
    label.Left:Set(0)
    label.Top:Set(0)
    label.Width:Set(1)
    label.Height:Set(1)
    label.OnFrame = function(self)
        local at = view:Project({x, y, z})
        self.x, self.y = at[1] or at.x, at[2] or at.y
    end
    label:SetNeedsFrameUpdate(true)
    rawset(_G, '__m21_label', label)
end
