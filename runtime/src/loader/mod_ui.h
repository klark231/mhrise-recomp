#pragma once
#include <string>
struct lua_State;
struct NnsdkOverlayFrame;
namespace mod_lua {
void open_imgui(lua_State *);
void service_ui_frame();
int call_ui_callback(lua_State *, const char *id = nullptr);
bool script_section(const char *name);
bool ui_visible();
// Shown at the top of the MOD UI, since a script that fails while loading draws nothing
void script_error(const std::string &message);
void clear_script_errors();
// One that stopped happening (a callback or hook that has run without it since)
void script_error_over(const std::string &message);
#ifndef __ANDROID__
// The MOD UI in the game's own window (linux_main.cpp); ModUi.java has Android's
bool start_ui(float scale);
void resize_ui(float w, float h);
void show_ui(bool open);
bool ui_window_at(float x, float y);
void ui_touch(float x, float y, bool down);
void ui_key(int key, bool down);  // (an ImGuiKey)
bool overlay_pending();
void draw_overlay(const NnsdkOverlayFrame &);
#endif
} // namespace mod_lua
