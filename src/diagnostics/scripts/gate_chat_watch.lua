-- Notes in __chat what the scripts send: each text for the chat, and how many messages are none.
local seen = {texts = {}, others = 0, send = SessionSendChatMessage}
rawset(_G, '__chat', seen)
rawset(_G, 'SessionSendChatMessage', function(...)
    local message = arg[arg.n]
    if message.Chat then
        table.insert(seen.texts, message.text)
    else
        seen.others = seen.others + 1
    end
    return seen.send(unpack(arg))
end)
