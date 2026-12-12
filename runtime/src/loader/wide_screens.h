#pragma once
// The loading screen, dialog backdrops, map art and intro overlays with the game's window at another shape than 16:9
// (wide_screens.cpp)

struct lua_State;

namespace mod_lua {
// Puts the script that fits them to the canvas into the Lua state, when the window was built at another shape
void fit_wide_screens(lua_State *L);
}  // namespace mod_lua
