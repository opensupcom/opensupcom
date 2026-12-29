-- The setup screen: its widgets, as plain tables. Written for this repository. Not the game's
-- controls, which would bring a root frame with them.

BootstrapWidgets = {}

local S = BootstrapStrings

-- The text and its key, which tests go by.
local function texted(widget, key)
    if key != nil then
        widget.textKey = key
        widget.text = S.get(key)
    end
    return widget
end

function BootstrapWidgets.panel(id, x, y, w, h)
    return { id = id, kind = "panel", x = x, y = y, w = w, h = h,
             focusable = false }
end

-- A picture of the bundle, by its name in the manifest. In the middle of its box and without
-- being stretched; with `tile` it is repeated instead.
function BootstrapWidgets.image(id, x, y, w, h, asset, tile)
    return { id = id, kind = "image", x = x, y = y, w = w, h = h,
             focusable = false, value = asset, tile = tile and true or false }
end

function BootstrapWidgets.heading(id, x, y, w, h, key)
    return texted({ id = id, kind = "heading", x = x, y = y, w = w, h = h,
                    focusable = false }, key)
end

function BootstrapWidgets.label(id, x, y, w, h, key)
    return texted({ id = id, kind = "label", x = x, y = y, w = w, h = h,
                    focusable = false }, key)
end

function BootstrapWidgets.field(id, x, y, w, h, key, value)
    local widget = texted({ id = id, kind = "field", x = x, y = y, w = w,
                            h = h, focusable = true }, key)
    widget.value = value or ""
    return widget
end

function BootstrapWidgets.button(id, x, y, w, h, key)
    return texted({ id = id, kind = "button", x = x, y = y, w = w, h = h,
                    focusable = true }, key)
end

function BootstrapWidgets.choice(id, x, y, w, h, key, checked)
    local widget = texted({ id = id, kind = "choice", x = x, y = y, w = w,
                            h = h, focusable = true }, key)
    widget.checked = checked and true or false
    return widget
end

function BootstrapWidgets.help(id, x, y, w, h, key, forId)
    local widget = texted({ id = id, kind = "help", x = x, y = y, w = w,
                            h = h, focusable = false }, key)
    widget.helpFor = forId
    return widget
end

function BootstrapWidgets.status(id, x, y, w, h, key, severity, code)
    local widget = texted({ id = id, kind = "status", x = x, y = y, w = w,
                            h = h, focusable = false }, key)
    widget.severity = severity or "info"
    widget.code = code or ""
    return widget
end

-- -- The focus --
-- In the order of the widgets, without those that cannot be used.

function BootstrapWidgets.ring(widgets)
    local ids = {}
    for i = 1, table.getn(widgets) do
        local w = widgets[i]
        if w.focusable and (w.enabled == nil or w.enabled) then
            table.insert(ids, w.id)
        end
    end
    return ids
end

function BootstrapWidgets.indexOf(ids, id)
    for i = 1, table.getn(ids) do
        if ids[i] == id then return i end
    end
    return nil
end

-- Round and round. The same if there is none.
function BootstrapWidgets.step(widgets, focus, delta)
    local ids = BootstrapWidgets.ring(widgets)
    local n = table.getn(ids)
    if n == 0 then return focus end

    local at = BootstrapWidgets.indexOf(ids, focus)
    if at == nil then return ids[1] end

    -- `next` is a function of Lua.
    local target = at + delta
    while target > n do target = target - n end
    while target < 1 do target = target + n end
    return ids[target]
end

-- The last one first, for it is on top.
function BootstrapWidgets.hit(widgets, x, y)
    for i = table.getn(widgets), 1, -1 do
        local w = widgets[i]
        if w.focusable and (w.enabled == nil or w.enabled) then
            if x >= w.x and x < (w.x + w.w) and
               y >= w.y and y < (w.y + w.h) then
                return w
            end
        end
    end
    return nil
end
