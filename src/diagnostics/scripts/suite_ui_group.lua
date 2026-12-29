-- A group at a fixed place, kept in the global `name`. `parent` is the global of another control,
-- or '' for the root frame.
return function(name, parent, left, top, width, height, depth)
    local group = {}
    setmetatable(group, {__index = moho.control_methods})
    InternalCreateGroup(group, parent == '' and GetFrame(0) or rawget(_G, parent))
    group.Left:Set(left)
    group.Top:Set(top)
    group.Width:Set(width)
    group.Height:Set(height)
    group.Right:Set(left + width)
    group.Bottom:Set(top + height)
    group.Depth:Set(depth)
    rawset(_G, name, group)
end
