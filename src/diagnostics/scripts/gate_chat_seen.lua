-- How many texts were sent, the last of them, how many other messages, and what the chat window says.
-- Words have one space between them, because the window puts its lines together from words.
local seen, said = rawget(_G, '__chat'), ''
local function words(text)
    return (string.gsub(text, '%s+', ' '))
end
-- Since 3837 the chat of FAF keeps what was said apart from its window.
if DiskGetFileInfo('/lua/ui/game/chat/ChatModel.lua') then
    for _, entry in import('/lua/ui/game/chat/ChatModel.lua').GetSingleton().History() do
        said = said .. words(entry.Text) .. '|'
    end
else
    for _, line in import('/lua/ui/game/chat.lua').GUI.chatLines do
        said = said .. words(line.text:GetText()) .. '|'
    end
end
local count = table.getn(seen.texts)
return count, words(seen.texts[count] or ''), seen.others, said
