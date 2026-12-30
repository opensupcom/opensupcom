-- OpenSupcom's own box on FAF's score screen, which has no button to save the replay with. `day` is a date,
-- and `save` takes a name and answers with nothing or with the reason why it was not saved.
return function(look, dialog, profile, day, save)
    local UIUtil = import('/lua/ui/uiutil.lua')
    local Group = import('/lua/maui/group.lua').Group
    local Edit = import('/lua/maui/edit.lua').Edit
    -- The list in the menu plays no file whose name its own rules forbid, so they count here as well.
    local rules = import('/lua/ui/controls/filepicker.lua')
    local scaled, put = look.scaled, look.put

    local function taken(name)
        return GetSpecialFileInfo(profile, name, 'Replay') ~= nil
    end

    -- The map and the date, and a number if that is taken.
    local function suggestion()
        local map = LOC(SessionGetScenarioInfo().name) or ''
        local kept = ''
        for i = 1, string.len(map) do
            local byte = string.byte(map, i)
            if byte >= 32 and not rules.IsCharInvalid(byte) then
                kept = kept .. string.char(byte)
            end
        end
        kept = string.gsub(kept, '^%s+', '')
        if kept == '' then
            kept = 'Replay'
        end
        local name, number = nil, 0
        repeat
            number = number + 1
            local rest = ' ' .. day .. (number > 1 and ' ' .. number or '')
            local short = STR_Utf8SubString(kept, 1, rules.maxFilenameSize - string.len(rest))
            name = string.gsub(short, '%s+$', '') .. rest
        until not taken(name) or number == 99
        return name
    end

    local box = look.box(dialog)
    box.Depth:Set(function() return dialog.Depth() + 200 end)
    local emblem = look.emblem(box, scaled(40))
    local button = look.button(box, 'OpenSupcom save', 'Save')
    local said = look.words(box, '', 12, look.dim)

    local field = Group(box, 'OpenSupcom name')
    field.Depth:Set(function() return box.Depth() + 5 end)
    local border = look.frame(field, scaled(5))
    border('field_brd')
    local edit = Edit(field)
    edit.Depth:Set(function() return field.Depth() + 5 end)
    UIUtil.SetupEditStd(edit, look.text, '00000000', 'ff0e1116', look.accent, UIUtil.bodyFont, 13, rules.maxFilenameSize)
    edit:ShowBackground(false)
    edit:SetCaretColor(look.accent)

    local replaces = false -- the name that is taken and may be written over with the next click
    -- What the game's rules say is in its language, and our font has the Latin letters only.
    local function say(words, color, font)
        said:SetFont(font or 'Chakra Petch', 12)
        said:SetText(words)
        said:SetColor(color)
    end
    local function ready()
        replaces = false
        button:Enable()
        button.label:SetText('Save')
        button.label:SetColor(look.text)
        say('Only your last match is kept. Save it to watch it again later.', look.dim)
    end
    local function focus()
        edit:AcquireFocus()
        border('field_focus_brd')
    end
    -- The name is to be changed, or Enter pressed once more: that must not leave the score screen.
    local function refuse(words, font)
        say(words, look.warning, font)
        focus()
    end
    local function store()
        local name = edit:GetText()
        local wrong = rules.IsFilenameInvalid(name)
        if wrong then
            return refuse(LOCF(rules.errorMsg[wrong], rules.maxFilenameSize), UIUtil.bodyFont)
        end
        if taken(name) and replaces ~= name then
            replaces = name
            button.label:SetText('Replace')
            return refuse('There is a replay with this name. Replace it?')
        end
        local refused = save(name)
        if refused then
            return refuse(refused, UIUtil.bodyFont)
        end
        button.label:SetText('Save')
        button.label:SetColor(look.dim)
        button:Disable()
        say('Saved. It is under Replay in the main menu.', look.ok)
        -- Enter and Escape belong to the score screen again.
        edit:AbandonFocus()
    end

    button.OnClick = store
    local limit = edit.OnCharPressed
    edit.OnCharPressed = function(self, character)
        if rules.IsCharInvalid(character) then
            PlaySound(Sound({ Cue = 'UI_Menu_Error_01', Bank = 'Interface' }))
            return true
        end
        return limit(self, character)
    end
    edit.OnTextChanged = ready
    edit.OnEnterPressed = function()
        store()
        return true -- or the field would be emptied
    end
    edit.OnEscPressed = function(self)
        self:AbandonFocus()
        return true
    end
    -- A click into the edit comes here too, for it goes on to the parents.
    field.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' then
            focus()
        end
        return true
    end
    edit.OnKeyboardFocusChange = function() border('field_brd') end

    -- In the strip below the buttons of the screen, which end 73 above its lower edge, so that it hides
    -- nothing at any size of the window.
    local column = function() return emblem.Right() + scaled(10) end
    put(box, function() return box.Right() - math.max(scaled(420), said.Width() + scaled(74)) end,
        function() return box.Bottom() - scaled(60) end,
        function() return dialog.Right() - scaled(12) end,
        function() return dialog.Bottom() - scaled(7) end)
    put(field, column, function() return box.Top() + scaled(9) end,
        function() return button.Left() - scaled(8) end, function() return field.Top() + scaled(24) end)
    -- The letters begin at its top, and below the line of a "y" there has to be room.
    put(edit, function() return field.Left() + scaled(8) end,
        function() return math.floor((field.Top() + field.Bottom() - edit:GetFontHeight()) / 2) end,
        function() return field.Right() - scaled(8) end, function() return field.Bottom() - 1 end)
    put(button, function() return button.Right() - scaled(76) end, field.Top,
        function() return box.Right() - scaled(12) end, field.Bottom)
    said.Left:Set(column)
    said.Top:Set(function() return field.Bottom() + scaled(4) end)

    edit:SetText(suggestion())
    ready()
end
