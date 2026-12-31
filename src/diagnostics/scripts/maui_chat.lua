-- Notes each message that the chat sends in __m5.sent, and counts in __m5.hot how often the key B does
-- what it is bound to here. __m5.window() is what the lines of the chat window say, and __m5.commands() how many
-- of the messages were a command.
local seen = {sent = {}, hot = 0}
rawset(_G, '__m5', seen)
local send = SessionSendChatMessage
rawset(_G, 'SessionSendChatMessage', function(...)
    table.insert(seen.sent, arg[arg.n].text)
    return send(unpack(arg))
end)
IN_AddKeyMapTable({
    B = {
        action = 'UI_Lua rawget(_G, "__m5").hot = rawget(_G, "__m5").hot + 1',
        category = 'ui',
        order = 1,
    },
})
function seen.commands()
    local n = 0
    for _, text in seen.sent do if string.sub(text or '', 1, 1) == '/' then n = n + 1 end end
    return n
end
function seen.window()
    local said = ''
    if DiskGetFileInfo('/lua/ui/game/chat/ChatModel.lua') then -- FAF since 3837
        for _, entry in import('/lua/ui/game/chat/ChatModel.lua').GetSingleton().History() do
            said = said .. entry.Name .. entry.Text
        end
        return said
    end
    for _, line in import('/lua/ui/game/chat.lua').GUI.chatLines do
        said = said .. line.name:GetText() .. line.text:GetText()
    end
    return said
end
