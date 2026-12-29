-- Something is dragged with the left button from a control, or from the root frame for ''. The
-- global `cancelled` becomes true when that is cancelled.
return function(origin, cancelled)
    rawset(_G, cancelled, false)
    local dragger = {}
    setmetatable(dragger, {__index = moho.dragger_methods})
    InternalCreateDragger(dragger)
    dragger.OnCancel = function(self)
        rawset(_G, cancelled, true)
    end
    PostDragger(origin == '' and GetFrame(0) or rawget(_G, origin), 1, dragger)
end
