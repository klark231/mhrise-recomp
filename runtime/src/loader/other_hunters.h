#pragma once
// The other players' hunters or their effects left out of the picture in multiplayer, or shown as cones (other_hunters.cpp)

struct lua_State;

namespace mod_lua {
// Puts the script that hides them into the Lua state
void add_other_hunters(lua_State *L);
}  // namespace mod_lua
