#pragma once
// HDR10 output (<data>/hdr, at start): the game's picture and what goes over it, in Rec. 2020 with the PQ curve

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "nnsdk/ini.h"

namespace nvn::hdr {

inline bool wanted() {
    static const bool on = nnsdk::ini::on("hdr");
    return on;
}

// What the scene's highlights are fitted to: the peak of the Odin 3's and Thor's screen
constexpr float kDisplayPeakNits = 650;

// MH Rise's sharpening upscale from the scene's resolution to 1080p, which clamps what it writes to 1
constexpr uint64_t kUpscaleShader = 0x75cc74924ff2b1edull;

// MH Rise's last pass, the finished picture to the window in sRGB: pow(srgb, gamma) * scale + offset from its brightness setting
constexpr uint64_t kFinalShader = 0xcac367c73b6d69a9ull;
struct Brightness {
    float gamma, scale, offset;
};

// The clamps from 0 to 1 on what a shader stores keep only their 0. false if it stores nothing clamped
bool keep_highlights(std::vector<uint32_t>& spirv);

// sRGB to HDR10: the sRGB curve undone, Rec. 709 to Rec. 2020 (ITU-R BT.2087-0) and SMPTE ST 2084. Same as hdr10.comp
inline void to_hdr10(const float srgb[3], float white_nits, float hdr10[3]) {
    float linear[3];
    for (int k = 0; k < 3; k++)
        linear[k] = srgb[k] <= 0.04045f ? srgb[k] / 12.92f : powf((srgb[k] + 0.055f) / 1.055f, 2.4f);
    constexpr float kRec2020[3][3] = {
        {0.6274f, 0.3293f, 0.0433f}, {0.0691f, 0.9195f, 0.0114f}, {0.0164f, 0.0880f, 0.8956f}};
    for (int k = 0; k < 3; k++) {
        const float light = kRec2020[k][0] * linear[0] + kRec2020[k][1] * linear[1] + kRec2020[k][2] * linear[2];
        const float y = powf(std::clamp(light * white_nits / 10000.0f, 0.0f, 1.0f), 0.1593017578125f);
        hdr10[k] = powf((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f);
    }
}

}  // namespace nvn::hdr
