-- The setup screen: where everything is. Written for this repository. Texts are named by their
-- keys and are in strings_en.lua. Everything is in units of the frame (BootstrapEnv.width x
-- height); the drawing scales them.

BootstrapLayout = {}

local W = BootstrapWidgets

-- One column, which also fits long texts.
local MARGIN   = 80
local ROW_H    = 44
local GAP      = 14
-- Two lines of text, because translations are longer.
local HELP_H   = 52

-- Close to the field above it, which it explains.
local HELP_GAP = 9
local BROWSE_W = 150
local GUTTER   = 48    -- between the brand column and the form

-- What there is about the log, in the lower margin.
local LOG_H        = 34
local LOG_BUTTON_W = 150
local LOG_CHOICE_W = 370

-- The rest is for the picture on the left.
local FORM_FRACTION = 0.60

-- Of the column on the left.
local MARK_FRACTION = 0.85

-- As high as the picture gets at that width.
local MARK_H = 320

-- The list of what was found. Four rows fit: 348 - 2*18 - 28 - 6 - 26 - 8 = 244, and 244 / (32
-- + 20 + 6) = 4. Setup.MAX_CANDIDATES has to agree.
local DISC_PAD  = 18
local DISC_HEAD = 28   -- "Found on this computer"
local DISC_ROW  = 32   -- the clickable path
local DISC_NOTE = 20   -- "Forged Alliance, in a Steam library"
local DISC_GAP  = 6
local DISC_FOOT = 26   -- the recognised-profile line

function BootstrapLayout.build(model)
    local width  = model.width
    local height = model.height

    local inner  = math.floor(width * FORM_FRACTION)
    local left   = width - MARGIN - inner        -- the form's left edge
    local brand  = left - GUTTER - MARGIN        -- the brand column's width

    local widgets = {}
    local function add(w) table.insert(widgets, w) end

    add(W.panel("panel.background", 0, 0, width, height))

    -- The picture keeps its shape and begins at the top of the box.
    local logo_w = math.floor(brand * MARK_FRACTION)
    local logo_x = MARGIN + math.floor((brand - logo_w) / 2)
    add(W.image("image.brand", logo_x, MARGIN, logo_w, MARK_H, "logo"))

    -- -- What was found, below the picture --
    -- Before the form, because the keyboard goes through the widgets in this order.
    local disc_y = MARGIN + MARK_H + GAP
    local disc_h = (height - MARGIN - ROW_H - GAP) - disc_y
    BootstrapLayout.discovery(model, add, MARGIN, disc_y, brand, disc_h)

    -- The address, on the height of the buttons, and in the middle below the picture.
    local url = W.label("label.url", logo_x, height - MARGIN - ROW_H, logo_w,
                        ROW_H, "brand.url")
    url.colourRole = "accent"
    url.align = "centre"
    add(url)

    -- Somebody who has asked for this screen needs no welcome.
    local again = model.askedFor and ".again" or ""
    local y = MARGIN
    add(W.heading("heading.title", left, y, inner, ROW_H, "setup.title" .. again))
    y = y + ROW_H + GAP

    add(W.label("label.intro", left, y, inner, HELP_H, "setup.intro" .. again))
    y = y + HELP_H + (GAP * 2)

    -- -- Forged Alliance (required) --
    local field_w = inner - BROWSE_W - GAP

    add(W.label("label.fa", left, y, inner, 24, "field.fa.label"))
    y = y + 24 + 4

    local fa = W.field("field.fa", left, y, field_w, ROW_H,
                       nil, model.faPath)
    fa.severity, fa.code = model.faSeverity, model.faCode
    add(fa)
    add(W.button("button.browse.fa", left + field_w + GAP, y,
                 BROWSE_W, ROW_H, "button.browse"))
    y = y + ROW_H + HELP_GAP

    add(W.help("help.fa", left, y, inner, HELP_H,
               BootstrapLayout.helpKey(model, "field.fa", "field.fa.help"),
               "field.fa"))
    y = y + HELP_H + GAP

    -- -- FAF (may be missing) --
    add(W.label("label.faf", left, y, inner, 24, "field.faf.label"))
    y = y + 24 + 4

    local faf = W.field("field.faf", left, y, field_w, ROW_H,
                        nil, model.fafPath)
    faf.severity, faf.code = model.fafSeverity, model.fafCode
    add(faf)
    add(W.button("button.browse.faf", left + field_w + GAP, y,
                 BROWSE_W, ROW_H, "button.browse"))
    y = y + ROW_H + HELP_GAP

    add(W.help("help.faf", left, y, inner, HELP_H,
               BootstrapLayout.helpKey(model, "field.faf", "field.faf.help"),
               "field.faf"))
    y = y + HELP_H + GAP

    -- A line between the folders and the choice below.
    add(W.image("divider.route", left, y, inner, 8, "divider_horz", true))
    y = y + 8 + GAP

    -- -- With or without FAF --
    -- Both have to be chosen; an empty field alone decides nothing.
    local half = (inner - GAP) / 2
    local retail = W.choice("choice.retail", left, y, half, ROW_H,
                            "choice.retail.label", model.profile == "retail")
    add(retail)
    local withFaf = W.choice("choice.faf", left + half + GAP, y, half, ROW_H,
                             "choice.faf.label", model.profile == "faf")
    add(withFaf)
    y = y + ROW_H + HELP_GAP

    -- Of the one with the focus, else of the one that is chosen.
    local choiceHelp = "choice.retail.help"
    if model.focus == "choice.faf" or (model.focus != "choice.retail" and model.profile == "faf") then
        choiceHelp = "choice.faf.help"
    end
    add(W.help("help.choice", left, y, inner, HELP_H, choiceHelp,
               "choice.retail"))
    y = y + HELP_H + GAP

    -- -- The window --
    -- Its help is beside it, for there is no room below. Who comes back has read it, and gets a
    -- button there that goes round the steps of the ground's detail.
    add(W.choice("choice.fullscreen", left, y, half, ROW_H,
                 "choice.fullscreen.label", model.fullScreen))
    if model.askedFor then
        add(W.button("button.ground", left + half + GAP, y, half, ROW_H,
                     "button.ground." .. model.groundDetail))
    else
        local fullScreenHelp = W.label("label.fullscreen", left + half + GAP, y, half, ROW_H,
                                       "choice.fullscreen.help")
        fullScreenHelp.colourRole = "textDim"
        fullScreenHelp.textRole = "help"
        add(fullScreenHelp)
    end
    y = y + ROW_H + GAP

    -- -- How it stands --
    -- The color comes from the settings and the text from what is going on: while the dialog is
    -- open a missing folder is still missing.
    local blocked = model.blockingMessage != nil
    local statusSeverity = "info"
    if blocked then statusSeverity = "error" end

    local statusKey = "status.ready"
    if model.dialogOpen then
        statusKey = "status.busy"
    elseif blocked then
        statusKey = nil
    end

    local status
    if statusKey != nil then
        status = W.status("status.summary", left, y, inner, ROW_H,
                          statusKey, statusSeverity, model.blockingCode or "")
    else
        -- The host's own words for what has no text here.
        status = W.status("status.summary", left, y, inner, ROW_H, nil,
                          statusSeverity, model.blockingCode or "")
        status.text = model.blockingMessage
        status.textKey = model.blockingKey or ""
    end
    add(status)

    -- -- Buttons --
    -- As wide as the form, and the keys between them.
    local button_y = height - MARGIN - ROW_H
    local hint = W.label("label.hint", left + 160 + GAP, button_y, inner - 160 - 200 - GAP * 2,
                         ROW_H, "hint.keys" .. again)
    hint.colourRole = "textDim"
    hint.textRole = "help"
    hint.align = "centre"
    add(hint)
    local apply = W.button("button.apply", width - MARGIN - 200, button_y,
                           200, ROW_H, "button.apply")
    -- Grey and not hidden, so that one can see where it goes.
    apply.enabled = model.canContinue
    add(apply)

    local way = model.askedFor and "button.back" or "button.quit"
    add(W.button(way, left, button_y, 160, ROW_H, way))

    -- -- The log --
    -- Small and below everything else, for most people never need it.
    local log_y = height - MARGIN + (MARGIN - LOG_H) / 2
    local show_x = width - MARGIN - LOG_CHOICE_W - GAP - LOG_BUTTON_W
    -- From the left edge of the screen on, because a folder can stand there.
    local ask = W.label("label.log", MARGIN, log_y, show_x - GAP - MARGIN, LOG_H,
                        model.logFolder and "log.at" or "log.title")
    if model.logFolder then ask.text = ask.text .. model.logFolder end
    ask.colourRole = "textDim"
    ask.textRole = "help"
    ask.align = "right"
    add(ask)
    local show = W.button("button.log", show_x, log_y, LOG_BUTTON_W, LOG_H, "button.log")
    show.textRole = "help"
    add(show)
    local detailed = W.choice("choice.log", width - MARGIN - LOG_CHOICE_W, log_y, LOG_CHOICE_W, LOG_H,
                              "choice.log.label", model.detailedLog)
    detailed.textRole = "help"
    add(detailed)

    return widgets
end

-- -- The list of what was found --
-- Each is a button with a line below it, so the keyboard gets to it as well.
function BootstrapLayout.discovery(model, add, x, y, w, h)
    add(W.panel("panel.discovery", x, y, w, h))

    local left  = x + DISC_PAD
    local inner = w - (DISC_PAD * 2)
    local at    = y + DISC_PAD

    local title = W.label("label.discovery", left, at, inner, DISC_HEAD,
                          "discovery.title")
    title.colourRole = "heading"
    add(title)
    at = at + DISC_HEAD + DISC_GAP

    local rows = model.candidates or {}
    local n = table.getn(rows)

    if n == 0 then
        -- It says so when nothing was found.
        local none = W.label("label.discovery.empty", left, at, inner,
                             DISC_ROW + DISC_NOTE, "discovery.empty")
        none.colourRole = "textDim"
        none.textRole = "help"
        add(none)
    end

    for i = 1, n do
        local row = rows[i]
        -- No key: the text is a path.
        local pick = W.button("candidate." .. i, left, at, inner, DISC_ROW)
        pick.text  = row.path
        pick.align = "left"
        -- Its end tells one path from another.
        pick.elide = "front"
        -- For setup.lua only.
        pick.path = row.path
        pick.candidateKind = row.kind
        add(pick)
        at = at + DISC_ROW

        local note = W.label("candidate." .. i .. ".note", left, at, inner,
                             DISC_NOTE)
        note.text = row.note
        note.textRole = "help"
        -- One that is not complete is offered as well and says so.
        note.colourRole = row.usable and "textDim" or "warning"
        add(note)
        at = at + DISC_NOTE + DISC_GAP
    end

    -- -- What the chosen folder is --
    -- At the bottom, for it has nothing to do with the list.
    local foot = W.label("label.recognised", left,
                         y + h - DISC_PAD - DISC_FOOT, inner, DISC_FOOT,
                         model.recognisedKey)
    foot.colourRole = model.recognisedRole
    add(foot)
end

-- The help of the widget with the focus, else the field's own.
function BootstrapLayout.helpKey(model, widgetId, fallback)
    if model.focus == widgetId then return fallback end
    if model.focus == ("button.browse." .. string.sub(widgetId, 7)) then
        return "button.browse.help"
    end
    return fallback
end
