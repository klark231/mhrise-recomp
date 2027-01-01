// A frame's picture could wait for the GPU twice: as finished game state until the sync of an older frame, and as command
// lists behind the frame before. Waiting before the controller is read instead takes that time out of the input lag.
// next_delay() is get_wait_time() of Mesa's anti-lag layer (src/vulkan/anti-lag-layer/anti_lag_layer.c,
// Copyright 2025 Valve Corporation, MIT, see THIRD_PARTY_NOTICES.md).

#include "nnsdk/nvn/late_input.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>

#include "nnsdk/nvn/flags.h"
#include "nnsdk/nvn/objects.h"
#include "nnsdk/runtime.h"

namespace {

std::atomic<int64_t> g_lists_begun{0}, g_gpu_work{0};
std::atomic<int64_t> g_queued_ns{-1};  // how long the newest frame's work waited for the GPU, -1 once used
thread_local bool t_lists_ended = false;

struct FrameInputs {
    std::mutex m;
    int64_t waiting[2] = {};  // oldest first: frames the game has finished and not yet drawn
    int count = 0;
    int64_t last = 0;
} g_inputs;

int64_t next_delay(int64_t queued) {
    constexpr int64_t kTarget = 4'000'000, kTooLong = 100'000'000;
    static int64_t base = 0, adaptation = 0;
    int64_t now = 0;
    if (queued >= 0) {
        if (queued < kTarget / 2 && adaptation <= 0) {
            base /= 2;
            now = -base;
        } else {
            const int64_t difference = queued - kTarget;
            base = std::max<int64_t>(0, base + difference / 32);
            now = difference / 2 - adaptation / 4;
        }
    }
    int64_t delay = base + now;
    adaptation = now;
    if (delay > kTooLong) base = adaptation = delay = 0;
    return std::max<int64_t>(0, delay);
}

}  // namespace

void nvn::late_input::lists_begun() {
    if (g_lists_begun.load(std::memory_order_relaxed) == 0) g_lists_begun.store(now_ns(), std::memory_order_relaxed);
}

void nvn::late_input::lists_ended() {
    t_lists_ended = true;
    std::lock_guard lock(g_inputs.m);
    if (!g_inputs.count) {
        g_inputs.last = nnsdk::last_input_read_ns();
        return;
    }
    g_inputs.last = g_inputs.waiting[0];
    g_inputs.waiting[0] = g_inputs.waiting[1];
    g_inputs.count--;
}

int64_t nvn::late_input::frame_input_ns() {
    std::lock_guard lock(g_inputs.m);
    return g_inputs.last;
}

void nvn::late_input::gpu_work_sent() { g_gpu_work.store(now_ns(), std::memory_order_release); }

void nvn::late_input::frame_sync_done(bool waited) {
    if (!std::exchange(t_lists_ended, false)) return;
    const int64_t sent = g_gpu_work.load(std::memory_order_acquire), begun = g_lists_begun.exchange(0);
    g_queued_ns.store(waited && sent >= begun ? now_ns() - sent : 0, std::memory_order_release);
}

void nnsdk_before_input() {
    const int64_t delay = next_delay(g_queued_ns.exchange(-1, std::memory_order_acquire));
    if (delay && !NVN_FLAG("no_late_input")) std::this_thread::sleep_for(std::chrono::nanoseconds(delay));
}

void nnsdk_before_rendering() {
    std::lock_guard lock(g_inputs.m);
    if (g_inputs.count == 2) g_inputs.waiting[0] = g_inputs.waiting[1], g_inputs.count--;  // (a frame without lists)
    g_inputs.waiting[g_inputs.count++] = nnsdk::last_input_read_ns();
}
