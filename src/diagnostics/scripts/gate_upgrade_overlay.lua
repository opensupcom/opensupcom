-- What FAF shows over a commander at an upgrade, nothing if it is not there.
return function(id)
    local overlay = import('/lua/ui/notify/notifyoverlay.lua').overlays[id]
    return overlay and overlay.progress:GetText() or ''
end
