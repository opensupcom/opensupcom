#pragma once

struct lua_State;

namespace osc::lua {

/// SessionSendChatMessage([client or clients,] message): to everybody, oneself too, if none is
/// named (exe 0x00893720).
int l_SessionSendChatMessage(lua_State* L);

/// Once in a frame: gives what has come to ReceiveChat of gamemain.lua (exe 0x00844710).
void deliver_chat(lua_State* L);

/// For a new start of the interface.
void forget_chat(lua_State* L);

} // namespace osc::lua
