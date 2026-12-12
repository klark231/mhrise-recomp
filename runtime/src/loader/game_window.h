#pragma once
// The game's window at the aspect ratio chosen in the settings (Display → Aspect ratio), so the game renders the
// wider picture itself, with more of the world to the sides, instead of a 16:9 one widened (game_window.cpp).

struct Module;

namespace game_window {

// Before the game starts: width and height are the phone's window (for Stretch). The patch takes effect from the
// game's start; changed while it runs, the next start.
void configure(Module& main, int width, int height);

// Display → Render at the chosen shape (on unless <data>/no_native_aspect, read once at start). Off: none of the
// aspect ratio's changes to the game (this window patch, the camera in game_frame.cpp, the HUD narrowed back in the
// executor); the game draws its own 16:9 frame and the picture is only stretched or boxed to the chosen shape.
bool enabled();

// The shape configure built the game's window at, 0 if it stayed 16:9 (its detailed map then needs map_fix.cpp)
double shape();

}  // namespace game_window
