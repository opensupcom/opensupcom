-- FAF's own shapes on the map, around a point.
local function find_view()
    local views = import('/lua/ui/game/worldview.lua').GetWorldViews()
    if views.WorldCamera then
        return views.WorldCamera
    end
    for name, view in pairs(views) do
        if name ~= 'MiniMap' then
            return view
        end
    end
    -- A match from --map has no interface and so no view.
    local WorldView = import('/lua/ui/controls/worldview.lua').WorldView
    local view = WorldView(GetFrame(0), 'WorldCamera', 1, false)
    view:Register('WorldCamera', nil, '__osc map-paint capture', 2)
    rawset(_G, '__osc_capture_map_paint_view', view)
    return view
end

return function(x, y, z)
    local view = find_view()
    local Line = import('/lua/ui/game/shapes/LineShape.lua')
    local Circle = import('/lua/ui/game/shapes/CircleShape.lua')
    local Square = import('/lua/ui/game/shapes/SquareShape.lua')
    local line = Line.CreateLineShape(view, {x - 24, y, z - 12}, {x + 24, y, z - 12}, 'FFFF00FF', 0.8)
    -- The current FAF has a parameter too many in LineShape.__init, which moves color and thickness. Set
    -- right for this picture only.
    line.Color = 'FFFF00FF'
    line.Thickness = 0.8
    rawset(_G, '__osc_capture_map_paint', {
        line,
        Circle.CreateCircleShape(view, {x - 13, y, z + 13}, 12, 'FFFFFF00', 0.8),
        Square.CreateSquareShape(view, {x + 17, y, z + 14}, 9, 'FF00FFFF', 0.8),
    })
end
