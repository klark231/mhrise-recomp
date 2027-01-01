#pragma once
// Servicios internos de libnnsdk.so compartidos entre módulos (os, libc…).

#include "nnsdk/host.h"

namespace nnsdk {

const NnsdkHost& host();

// Cada hilo nuevo del juego avisa al loader (pila alternativa para el crash handler).
void on_thread_start();

// Docked mode (oe.cpp): <datos>/dock_mode when the game started. The game thinks it's on the dock (TV output, a
// controller instead of the handheld): its own docked resolution, about twice the pixels.
bool docked();
// Width over height of the picture the game draws (view_* at start, oe.cpp)
float view_aspect();

// Replaces one instruction of main's code (cheats.cpp)
bool write_main_code(size_t offset, uint32_t instruction);
// When the game last read the connected controller (CLOCK_MONOTONIC, hid.cpp)
int64_t last_input_read_ns();
// Whether the game gets more memory than a console has (os_memory.cpp)
bool extended_memory();
// From nnsdk_attach (game_fixes.cpp)
void fix_game_code();
// With <data>/hdr: the brightest the scene's tone mapping goes, in times the game's white
void set_scene_peak(float peak);

}  // namespace nnsdk
