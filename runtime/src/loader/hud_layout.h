#pragma once
// The HUD layout on the game's own GUI panels (hud_layout.cpp)

struct lua_State;

namespace mod_lua {
// Puts the script that moves and sizes the HUD's parts into the Lua state
void add_hud_layout(lua_State *L);
}  // namespace mod_lua
