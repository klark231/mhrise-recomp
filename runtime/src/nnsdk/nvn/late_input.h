#pragma once
// The game's frame starts as late as the GPU allows, so that the controller is read later (late_input.cpp)

#include <cstdint>

namespace nvn::late_input {

// The thread that gives a frame's lists to the queue, before the first one and after the last
void lists_begun();
void lists_ended();
// The first work of a frame is with the GPU (executor)
void gpu_work_sent();
// The first sync wait after a frame's last list: the GPU is done with the frame before it, and whether that took waiting
void frame_sync_done(bool waited);
// When the controller was read for the frame whose lists have just ended
int64_t frame_input_ns();

}  // namespace nvn::late_input

// The loader calls these at two points of the game's frame, where a build with Lua can (application_lua.cpp)
extern "C" void nnsdk_before_input();
extern "C" void nnsdk_before_rendering();
