-- Controls that change themselves or each other in their OnFrame. Each counts its calls in a global
-- whose name ends in _n.
local function on_frame(name, act)
    local control, calls = rawget(_G, name), name .. '_n'
    rawset(_G, calls, 0)
    control:DisableHitTest()
    control.OnFrame = function(self, dt)
        rawset(_G, calls, rawget(_G, calls) + 1)
        if act then act(self) end
    end
    control:SetNeedsFrameUpdate(true)
    return control
end

-- The parent moves, and the child is laid out from it.
local parent = on_frame('_of_par', function(self)
    self.Top:Set(600 + rawget(_G, '_of_par_n') * 10)
end)
on_frame('_of_kid').Top:Set(function() return parent.Top() + 5 end)

-- One switches its own OnFrame off, and the one made after it goes on.
on_frame('_of_dis', function(self)
    self:SetNeedsFrameUpdate(false)
end)
on_frame('_of_after')

-- As gamemain.lua does it: a picture destroys itself and goes on using itself. Its child must not be
-- called any more.
rawset(_G, '_of_fade_err', '')
on_frame('_of_fade', function(self)
    local ok, why = pcall(function()
        self:Destroy()
        self:SetAlpha(0, true)
    end)
    if not ok then rawset(_G, '_of_fade_err', tostring(why)) end
end)
on_frame('_of_fadekid')

-- One destroys another, which would have been next.
on_frame('_of_killer', function(self)
    local victim = rawget(_G, '_of_victim')
    if victim then victim:Destroy() end
end)
on_frame('_of_victim')
