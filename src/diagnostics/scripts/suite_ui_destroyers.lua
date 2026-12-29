-- Controls that end while they are in use: _lc_doomed destroys itself in its OnFrame, and _lc_c its
-- parent _lc_p at a press. _lc_p_fired says whether _lc_p heard of the press after that. _lc_sib
-- counts its frames beside them.
local sibling, doomed = rawget(_G, '_lc_sib'), rawget(_G, '_lc_doomed')
rawset(_G, '_lc_sib_frames', 0)
sibling.OnFrame = function(self, dt)
    rawset(_G, '_lc_sib_frames', rawget(_G, '_lc_sib_frames') + 1)
end
sibling:SetNeedsFrameUpdate(true)
doomed.OnFrame = function(self, dt)
    self:Destroy()
end
doomed:SetNeedsFrameUpdate(true)

rawset(_G, '_lc_p_fired', false)
rawget(_G, '_lc_p').HandleEvent = function(self, event)
    if event.Type == 'ButtonPress' then
        rawset(_G, '_lc_p_fired', true)
    end
    return true
end
rawget(_G, '_lc_c').HandleEvent = function(self, event)
    if event.Type == 'ButtonPress' then
        self:GetParent():Destroy()
    end
    return false
end
