-- Reads FAF's notes from the profile, as the start of the next match does. Returns how many there are, and
-- the first that is not the one FAF ships.
import('/lua/ui/notify/customiser.lua').InitMessages()
local kept = import('/lua/utf.lua').UnescapeTable(
    import('/lua/user/prefs.lua').GetFromCurrentProfile('Notify_Messages_ESC'))
local count, wrong = 0, ''
for category, texts in import('/lua/ui/notify/defaultmessages.lua').defaultMessages do
    for source, text in texts do
        count = count + 1
        if wrong == '' and kept[category][source] ~= text then
            wrong = source .. ' is "' .. tostring(kept[category][source]) .. '" and not "' .. text .. '"'
        end
    end
end
return count, wrong
