// Linux entry: an SDL window and its controllers around the loader, as android_main.cpp is for the APK.
// Usage: mhrise <data folder>   (exefs/, romfs/ and aoc/<index>/ inside, or where its rutas.txt says)

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <pthread.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "loader/pad.h"
#include "loader/run.h"
#include "nnsdk/rutas.h"
#ifdef MHRISE_LUA_DEBUG
#include <imgui.h>

#include "loader/mod_ui.h"
#endif

namespace {

RunConfig g_cfg;
NnsdkInput g_input;
NnsdkWindow g_window_state;
uint64_t g_key_buttons = 0, g_axis_buttons = 0;

constexpr float kDeadZone = 0.12f, kTrigger = 0.35f;  // as the Android settings start

// By position: the bottom button is the console's B.
uint64_t button_for(Uint8 button) {
    switch (button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return kB;
        case SDL_GAMEPAD_BUTTON_EAST: return kA;
        case SDL_GAMEPAD_BUTTON_WEST: return kY;
        case SDL_GAMEPAD_BUTTON_NORTH: return kX;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return kL;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return kR;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return kStickL;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return kStickR;
        case SDL_GAMEPAD_BUTTON_START: return kPlus;
        case SDL_GAMEPAD_BUTTON_BACK: return kMinus;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return kUp;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return kDown;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return kLeft;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return kRight;
        default: return 0;
    }
}

void publish() { g_input.buttons = g_key_buttons | g_axis_buttons; }

void read_axes(SDL_Gamepad* pad) {
    auto axis = [&](SDL_GamepadAxis a) { return static_cast<float>(SDL_GetGamepadAxis(pad, a)) / 32767.0f; };
    float lx = axis(SDL_GAMEPAD_AXIS_LEFTX), ly = axis(SDL_GAMEPAD_AXIS_LEFTY);
    float rx = axis(SDL_GAMEPAD_AXIS_RIGHTX), ry = axis(SDL_GAMEPAD_AXIS_RIGHTY);
    dead_zone(&lx, &ly, kDeadZone);
    dead_zone(&rx, &ry, kDeadZone);
    g_input.sticks[0] = to_stick(lx);
    g_input.sticks[1] = to_stick(-ly);
    g_input.sticks[2] = to_stick(rx);
    g_input.sticks[3] = to_stick(-ry);
    g_axis_buttons = stick_directions(lx, ly, rx, ry);
    if (axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kTrigger) g_axis_buttons |= kZL;
    if (axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kTrigger) g_axis_buttons |= kZR;
    publish();
}

void release_pad() {
    for (auto& s : g_input.sticks) s = 0;
    g_key_buttons = g_axis_buttons = 0;
    g_input.latched = 0;
    publish();
}

void touch(const SDL_TouchFingerEvent& e, uint32_t state) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(g_cfg.native_window), &w, &h);
    const uint64_t point = touch_position(e.x * static_cast<float>(w), e.y * static_cast<float>(h));
    g_input.touch_last = point;
    if (e.type == SDL_EVENT_FINGER_DOWN) g_input.touch_start = point;
    g_input.touch_state = state;
    if (e.type == SDL_EVENT_FINGER_DOWN) g_input.touch_serial++;
}

void store_window_size() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(g_cfg.native_window), &w, &h);
    g_window_state.size = static_cast<uint64_t>(h) << 32 | static_cast<uint32_t>(w);
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(static_cast<SDL_Window*>(g_cfg.native_window)));
    g_window_state.refresh_hz = mode ? mode->refresh_rate : 0;
#ifdef MHRISE_LUA_DEBUG
    mod_lua::resize_ui(static_cast<float>(w), static_cast<float>(h));
#endif
}

#ifdef MHRISE_LUA_DEBUG
ImGuiKey ui_key_for(Uint8 button) {
    switch (button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return ImGuiKey_GamepadFaceDown;
        case SDL_GAMEPAD_BUTTON_EAST: return ImGuiKey_GamepadFaceRight;
        case SDL_GAMEPAD_BUTTON_WEST: return ImGuiKey_GamepadFaceLeft;
        case SDL_GAMEPAD_BUTTON_NORTH: return ImGuiKey_GamepadFaceUp;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ImGuiKey_GamepadL1;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ImGuiKey_GamepadR1;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
        default: return ImGuiKey_None;
    }
}

void toggle_mod_ui() {
    const bool open = !mod_lua::ui_visible();
    mod_lua::show_ui(open);
    if (open) SDL_ShowCursor();
    else SDL_HideCursor();
    release_pad();
}

// The MOD UI's share of the input: L3 + R3 open and close it, and it has the controller while it's open.
bool mod_ui_event(const SDL_Event& e) {
    static bool sticks[2] = {};
    static SDL_FingerID ui_finger = 0;  // the one the UI follows until it lifts (0 is never a finger)
    switch (e.type) {
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
            const bool left = e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK;
            if (left || e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                sticks[left] = e.gbutton.down;
                if (e.gbutton.down && sticks[!left]) {
                    toggle_mod_ui();
                    return true;
                }
            }
            const bool open = mod_lua::ui_visible();
            const ImGuiKey key = ui_key_for(e.gbutton.button);
            if (key != ImGuiKey_None && (open || !e.gbutton.down)) mod_lua::ui_key(key, e.gbutton.down);
            return open && e.gbutton.down;
        }
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: return mod_lua::ui_visible();
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(g_cfg.native_window), &w, &h);
            const float x = e.tfinger.x * static_cast<float>(w), y = e.tfinger.y * static_cast<float>(h);
            const bool touching = e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION;
            if (e.type == SDL_EVENT_FINGER_DOWN && !ui_finger && (mod_lua::ui_visible() || mod_lua::ui_window_at(x, y)))
                ui_finger = e.tfinger.fingerID;
            if (e.tfinger.fingerID != ui_finger) return touching && mod_lua::ui_visible();
            mod_lua::ui_touch(x, y, touching);
            if (!touching) ui_finger = 0;
            return true;
        }
        default: return false;
    }
}
#endif

void on_event(const SDL_Event& e) {
#ifdef MHRISE_LUA_DEBUG
    if (mod_ui_event(e)) return;
#endif
    switch (e.type) {
        case SDL_EVENT_GAMEPAD_ADDED:
            if (SDL_Gamepad* pad = SDL_OpenGamepad(e.gdevice.which)) printf("[input] controller \"%s\"\n", SDL_GetGamepadName(pad));
            else printf("[input] SDL_OpenGamepad: %s\n", SDL_GetError());
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            SDL_CloseGamepad(SDL_GetGamepadFromID(e.gdevice.which));
            release_pad();
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            g_key_buttons |= button_for(e.gbutton.button);
            latch(g_input, button_for(e.gbutton.button));
            publish();
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            g_key_buttons &= ~button_for(e.gbutton.button);
            publish();
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: read_axes(SDL_GetGamepadFromID(e.gaxis.which)); break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION: touch(e.tfinger, 1); break;
        case SDL_EVENT_FINGER_UP: touch(e.tfinger, 0); break;
        case SDL_EVENT_FINGER_CANCELED: touch(e.tfinger, 2); break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            store_window_size();
            g_window_state.serial++;
            break;
        default: break;
    }
}

void* game_main(void*) {
    nier_run(g_cfg);
    SDL_Event quit{.type = SDL_EVENT_QUIT};
    SDL_PushEvent(&quit);
    return nullptr;
}

int fail(const char* what) {
    fprintf(stderr, "%s: %s\n", what, SDL_GetError());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 2) {
        printf("usage: %s <data folder>\n", argv[0]);
        return 2;
    }
    setenv("NIER_DATA", argv[1], 1);
    setenv("NIER_TRAZA_LIGERA", "1", 1);
    g_cfg.exefs = rutas::get().exefs;
    g_cfg.nnsdk = std::string(SDL_GetBasePath()) + "libnnsdk.so";
    g_cfg.watchdog_seconds = 0;
    g_cfg.input = &g_input;
    g_cfg.window_state = &g_window_state;

    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");  // the overlay's panel, with a mouse too
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) return fail("SDL_Init");
    SDL_Window* window = SDL_CreateWindow("Monster Hunter Rise", 1280, 720,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                              SDL_WINDOW_FULLSCREEN);
    if (!window) return fail("SDL_CreateWindow");
    SDL_HideCursor();
    g_cfg.native_window = window;
    g_window_state.window = window;
#ifdef MHRISE_LUA_DEBUG
    // Scripts are in the data folder, and the font is made for the display's height, which the window takes later.
    setenv("NIER_INTERNO", argv[1], 1);
    const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));
    if (!mode) return fail("SDL_GetDesktopDisplayMode");
    if (!mod_lua::start_ui(static_cast<float>(mode->h) * mode->pixel_density / 720)) return fail("MOD UI");
#endif
    store_window_size();

    pthread_t thread;
    if (pthread_create(&thread, nullptr, game_main, nullptr) != 0) return fail("pthread_create");
    pthread_detach(thread);
    SDL_Event e;
    while (SDL_WaitEvent(&e) && e.type != SDL_EVENT_QUIT) on_event(e);
    // Not exit(): that runs the static destructors under the game's threads (see android_main.cpp).
    fflush(stdout);
    _exit(0);
}
