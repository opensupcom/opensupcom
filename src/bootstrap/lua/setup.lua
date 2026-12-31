-- The setup screen: what it does. Written for this repository. It has only the `Bootstrap`
-- table, no import and no files. The fields are asked from Bootstrap.Config() in every frame;
-- all it keeps itself is which widget has the focus and what went wrong with the last dialog.

Setup = {}

local S = BootstrapStrings
local W = BootstrapWidgets

Setup.focus = "field.fa"
Setup.browseError = nil
Setup.logFolder = nil -- where the log is, if it could not be shown
Setup.widgets = {}

-- -- What is wrong --

local SEVERITY_RANK = { info = 1, warning = 2, error = 3 }

local function rank(severity)
    return SEVERITY_RANK[severity] or 1
end

-- The worst for that field, or nil: a warning must not hide an error.
local function worstFor(diagnoses, field)
    local worst = nil
    for i = 1, table.getn(diagnoses) do
        local d = diagnoses[i]
        if d.field == field then
            if worst == nil or rank(d.severity) > rank(worst.severity) then
                worst = d
            end
        end
    end
    return worst
end

local function firstError(diagnoses)
    for i = 1, table.getn(diagnoses) do
        if diagnoses[i].severity == "error" then return diagnoses[i] end
    end
    return nil
end

-- By its code, else the host's own words.
local function diagnosisText(d)
    local key = "diag." .. d.code
    if S.has(key) then return S.get(key), key end
    return d.message, ""
end

-- -- What was found --
-- Asked in every frame; the host remembers the answer.

-- By the exact text of content/discovery.hpp. What is not here is shown as it is.
local HOW_FOUND = {
    ["FAF client configuration"] = "discovery.found.fafClient",
    ["Steam library"]            = "discovery.found.steam",
    ["common install location"]  = "discovery.found.common",
}

local function howFoundText(howFound)
    local key = HOW_FOUND[howFound]
    if key != nil then return S.get(key) end
    return howFound or ""
end

-- As many as fit, see layout.lua.
Setup.MAX_CANDIDATES = 4

-- Forged Alliance first, because nothing works without it.
local function discoveries()
    local rows = {}
    local function take(kind)
        local found = Bootstrap.Candidates(kind)
        for i = 1, table.getn(found) do
            if table.getn(rows) < Setup.MAX_CANDIDATES then
                local c = found[i]
                -- "<what it is>, <where it was found>"
                local note = S.get("discovery.kind." .. c.kind) .. ", " ..
                             howFoundText(c.howFound)
                if not c.usable then
                    note = note .. " (" .. S.get("discovery.incomplete") .. ")"
                end
                table.insert(rows, { path = c.path, kind = c.kind,
                                     usable = c.usable, note = note })
            end
        end
    end
    take("fa")
    take("faf")
    return rows
end

-- What the folder in the field is. The host remembers it until the path changes.
local function recognised(faPath)
    if faPath == "" then
        return "recognised.none", "textDim"
    end
    local v = Bootstrap.Validate("fa", faPath)
    if v.detectedProfile == "faf" then
        return "recognised.faf", "ok"
    elseif v.detectedProfile == "retail" then
        return "recognised.retail", "ok"
    end
    return "recognised.unknown", "warning"
end

-- -- What the frame shows --

local function buildModel()
    local cfg = Bootstrap.Config()
    local diagnoses = Bootstrap.Diagnoses()

    local model = {}
    model.width  = BootstrapEnv.width
    model.height = BootstrapEnv.height
    model.focus  = Setup.focus
    model.askedFor = BootstrapEnv.askedFor

    model.faPath  = cfg.faPath.value
    model.fafPath = cfg.fafPath.value
    model.profile = cfg.profile.value
    model.fullScreen = cfg.fullScreen
    model.groundDetail = cfg.groundDetail
    model.detailedLog = cfg.detailedLog
    model.logFolder = Setup.logFolder

    local fa = worstFor(diagnoses, "content.faPath")
    model.faSeverity = fa and fa.severity or "info"
    model.faCode     = fa and fa.code or ""

    local faf = worstFor(diagnoses, "content.fafPath")
    model.fafSeverity = faf and faf.severity or "info"
    model.fafCode     = faf and faf.code or ""

    model.dialogOpen = Bootstrap.DialogOpen()

    model.candidates = discoveries()
    model.recognisedKey, model.recognisedRole = recognised(model.faPath)

    -- Once in the log as well.
    if not Setup.loggedDiscovery then
        Setup.loggedDiscovery = true
        local fa = table.getn(Bootstrap.Candidates("fa"))
        local faf = table.getn(Bootstrap.Candidates("faf"))
        local usable = 0
        for i = 1, table.getn(model.candidates) do
            if model.candidates[i].usable then usable = usable + 1 end
        end
        Bootstrap.Log("info", "discovery: fa=" .. fa .. " faf=" .. faf ..
                              " shown=" .. table.getn(model.candidates) ..
                              " usable=" .. usable)
    end

    local blocking = firstError(diagnoses)
    if Setup.browseError != nil then
        -- A dialog that did not open comes first.
        model.blockingMessage = Setup.browseError
        model.blockingCode    = "browse_failed"
        model.blockingKey     = ""
        model.canContinue     = false
    elseif blocking != nil then
        local text, key = diagnosisText(blocking)
        model.blockingMessage = text
        model.blockingCode    = blocking.code
        model.blockingKey     = key
        model.canContinue     = false
    else
        model.blockingMessage = nil
        model.blockingCode    = ""
        model.blockingKey     = ""
        model.canContinue     = true
    end

    return model
end

-- -- A frame --

function Setup.Frame(dt)
    local model = buildModel()
    local widgets = BootstrapLayout.build(model)

    -- The focus must not stay on something that cannot be used any more.
    local ring = W.ring(widgets)
    if W.indexOf(ring, Setup.focus) == nil then
        Setup.focus = ring[1] or ""
        if Setup.focus != "" then
            -- Another focus, another help text.
            model.focus = Setup.focus
            widgets = BootstrapLayout.build(model)
        end
    end

    for i = 1, table.getn(widgets) do
        local w = widgets[i]
        w.focused = (w.id == Setup.focus)
        -- Kept within the text, which may have become shorter.
        if w.kind == "field" then
            local n = string.len(w.value or "")
            local c = Setup.caret[w.id]
            if c == nil or c > n then c = n end
            if c < 0 then c = 0 end
            Setup.caret[w.id] = c
            w.caret = c
        end
    end

    Setup.widgets = widgets

    Bootstrap.SubmitFrame({
        width    = BootstrapEnv.width,
        height   = BootstrapEnv.height,
        scale    = BootstrapEnv.scale,
        language = S.language,
        title    = S.get(BootstrapEnv.askedFor and "setup.title.again" or "setup.title"),
        focus    = Setup.focus,
        widgets  = widgets,
    })
end

-- -- Keys and the mouse --

local function widgetById(id)
    for i = 1, table.getn(Setup.widgets) do
        if Setup.widgets[i].id == id then return Setup.widgets[i] end
    end
    return nil
end

-- A good FAF folder means playing with FAF, unless something has been chosen already. The other
-- way round nothing is chosen: an empty field says nothing.
local function maybeSelectFafRoute(path)
    local cfg = Bootstrap.Config()
    if cfg.profile.explicit then return end
    local v = Bootstrap.Validate("faf", path)
    if v.usable then
        Bootstrap.SetField("content.profile", "faf")
        Bootstrap.Log("info", "FAF route selected: the chosen folder is a "
                              .. "usable FAF install")
    end
end

-- The host does not set the field here, as it does after the dialog.
local function chooseFolder(kind, path)
    if kind == "faf" then
        Bootstrap.SetField("content.fafPath", path)
        maybeSelectFafRoute(path)
    else
        Bootstrap.SetField("content.faPath", path)
    end
end

-- Whoever has asked for this screen came out of the game and goes back into it, as it was.
local function leave()
    if BootstrapEnv.askedFor then
        Bootstrap.Back()
    else
        Bootstrap.Quit()
    end
end

local function activate(id)
    -- The button has its own path, so it does not matter if the list has changed.
    if string.sub(id, 1, 10) == "candidate." then
        local w = widgetById(id)
        if w != nil and w.path != nil and w.path != "" then
            Bootstrap.Log("info", "using found folder: " .. w.path)
            chooseFolder(w.candidateKind or "fa", w.path)
        end
        return
    end
    if id == "button.browse.fa" then
        Setup.browseError = nil
        Setup.browsing = "fa"
        Bootstrap.Browse("fa")
    elseif id == "button.browse.faf" then
        Setup.browseError = nil
        Setup.browsing = "faf"
        Bootstrap.Browse("faf")
    elseif id == "choice.retail" then
        Bootstrap.ChooseRetailOnly()
    elseif id == "choice.faf" then
        Bootstrap.SetField("content.profile", "faf")
    elseif id == "choice.fullscreen" then
        Bootstrap.SetField("display.mode", Bootstrap.Config().fullScreen and "windowed" or "fullscreen")
    elseif id == "button.ground" then
        local next = {low = "normal", normal = "high", high = "low"}
        Bootstrap.SetField("display.groundDetail", next[Bootstrap.Config().groundDetail])
    elseif id == "button.log" then
        local folder = Bootstrap.ShowLog()
        Setup.logFolder = folder != "" and folder or nil
    elseif id == "choice.log" then
        Bootstrap.SetField("log.detailed", Bootstrap.Config().detailedLog and "off" or "on")
    elseif id == "button.apply" then
        Bootstrap.Apply()
    elseif id == "button.quit" or id == "button.back" then
        leave()
    end
    -- Enter in a field does nothing: a path may be half typed.
end

local function focusedWidget()
    for i = 1, table.getn(Setup.widgets) do
        if Setup.widgets[i].id == Setup.focus then return Setup.widgets[i] end
    end
    return nil
end

local function fieldKeyFor(id)
    if id == "field.fa"  then return "content.faPath" end
    if id == "field.faf" then return "content.fafPath" end
    return nil
end

-- -- The caret --
-- For each field, 0 is before the first character. In bytes, but always over whole characters
-- of UTF-8. Where a click puts it only Bootstrap.CaretIndex can say.

Setup.caret = Setup.caret or {}

-- As it is now, because several keys can come within a frame.
local function valueOf(w)
    local cfg = Bootstrap.Config()
    if w.id == "field.fa"  then return cfg.faPath.value end
    if w.id == "field.faf" then return cfg.fafPath.value end
    return w.value or ""
end

local function caretOf(w)
    local n = string.len(valueOf(w))
    local c = Setup.caret[w.id]
    -- At the end if nothing is known, and never beyond it.
    if c == nil or c > n then c = n end
    if c < 0 then c = 0 end
    return c
end

local function setCaret(w, c)
    local n = string.len(valueOf(w))
    if c < 0 then c = 0 end
    if c > n then c = n end
    Setup.caret[w.id] = c
end

-- The byte after index c belongs to the character before it.
local function insideCharacter(s, c)
    if c <= 0 or c >= string.len(s) then return false end
    local b = string.byte(s, c + 1)
    return b >= 128 and b < 192
end

local function indexBefore(s, c)
    repeat c = c - 1 until not insideCharacter(s, c)
    return c
end

local function indexAfter(s, c)
    repeat c = c + 1 until not insideCharacter(s, c)
    return c
end

-- Replace the focused field's value, keeping the caret where the edit left it.
local function editFocused(fn)
    local w = focusedWidget()
    if w == nil then return end
    local field = fieldKeyFor(w.id)
    if field == nil then return end
    local newValue, newCaret = fn(valueOf(w), caretOf(w))
    if newValue == nil then return end
    Bootstrap.SetField(field, newValue)
    setCaret(w, newCaret)
end

function Setup.Key(key)
    -- Of no interest once something else is done.
    Setup.browseError = nil
    if key == "tab" or key == "down" then
        Setup.focus = W.step(Setup.widgets, Setup.focus, 1)
    elseif key == "shift-tab" or key == "up" then
        Setup.focus = W.step(Setup.widgets, Setup.focus, -1)
    elseif key == "enter" or key == "space" then
        activate(Setup.focus)
    elseif key == "escape" then
        leave()
    elseif key == "backspace" then
        editFocused(function(value, c)
            if c <= 0 then return nil end
            local from = indexBefore(value, c)
            return string.sub(value, 1, from) .. string.sub(value, c + 1), from
        end)
    elseif key == "delete" then
        editFocused(function(value, c)
            if c >= string.len(value) then return nil end
            return string.sub(value, 1, c) ..
                   string.sub(value, indexAfter(value, c) + 1), c
        end)
    elseif key == "left" then
        local w = focusedWidget()
        if w != nil and fieldKeyFor(w.id) != nil then
            setCaret(w, indexBefore(valueOf(w), caretOf(w)))
        end
    elseif key == "right" then
        local w = focusedWidget()
        if w != nil and fieldKeyFor(w.id) != nil then
            setCaret(w, indexAfter(valueOf(w), caretOf(w)))
        end
    elseif key == "home" then
        local w = focusedWidget()
        if w != nil and fieldKeyFor(w.id) != nil then setCaret(w, 0) end
    elseif key == "end" then
        local w = focusedWidget()
        if w != nil and fieldKeyFor(w.id) != nil then
            setCaret(w, string.len(valueOf(w)))
        end
    end
end

function Setup.Text(text)
    Setup.browseError = nil
    -- At the caret.
    editFocused(function(value, c)
        return string.sub(value, 1, c) .. text ..
               string.sub(value, c + 1), c + string.len(text)
    end)
end

-- A whole path, so it replaces what is there. It can be one from another computer, out of FAF's
-- own settings.
function Setup.Paste(text)
    Setup.browseError = nil
    editFocused(function() return text, string.len(text) end)
end

function Setup.Click(x, y)
    Setup.browseError = nil
    local w = W.hit(Setup.widgets, x, y)
    if w == nil then return end
    Setup.focus = w.id
    -- A click on a field also places the caret.
    if w.kind == "field" then
        Setup.caret[w.id] =
            Bootstrap.CaretIndex(w.value or "", w.w, x - w.x)
    else
        activate(w.id)
    end
end

-- -- The answer of the dialog --
-- Comes once.

function Setup.Browsed(status, path, err)
    if status == "chosen" then
        Setup.browseError = nil
        Bootstrap.Log("info", "folder chosen: " .. path)

        -- The host has set the field already.
        if Setup.browsing == "faf" then maybeSelectFafRoute(path) end
    elseif status == "cancelled" then
        -- No error. The field stays as it was.
        Setup.browseError = nil
    elseif status == "failed" then
        Setup.browseError = err
        Bootstrap.Log("warn", "folder chooser unavailable: " .. err)
    end
end
